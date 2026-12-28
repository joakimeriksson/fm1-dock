/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's engine (engine/: the public tables, run-time waveforms) for a browser: WebAssembly, with a small voice
 * allocator around it, for the AudioWorklet of docs/varia/varia-worklet.js (the import page's audition).
 *   modules/varia/wasm/build.sh  -> docs/varia/varia.wasm
 * The JS side writes a VAP3 patch (VA_PATCH_BYTES; or a VAP2, VA_PATCH_BYTES_V2: MFX off) at va_w_patch(), calls
 * va_w_load(), then va_w_note_on / off / midi and va_w_render(n) for each block (n <= VA_BLOCK), reading va_w_out(0) /
 * va_w_out(1). The patch's MFX (engine/va_mfx.c) plays on the voices' sum, as on the unit.
 * (The engine only: VARIA's module adds mono / legato / portamento, the arpeggiator and the parts on top of it.) */
#include "../engine/va_engine.h"
#include "../engine/va_mfx.h"
#include "../engine/va_math.h"

#define WEXPORT(name) __attribute__((export_name(#name)))
#define NV 12                                   /* voices (VARIA's own count) */
#define PER 32                                  /* partials a voice at most (4 x 8 unison stacks) */
#define POOL_WORDS (1 << 19)                    /* the run-time waveforms' tables (int16) */

/* (no libc: the compiler's calls for struct copies and clears) */
void *memset(void *d, int c, unsigned long n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
void *memmove(void *d, const void *s, unsigned long n)
{
    unsigned char *p = d; const unsigned char *q = s;
    if (p < q) while (n--) *p++ = *q++; else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
int memcmp(const void *a, const void *b, unsigned long n)
{
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}

static va_patch_t patch;
static va_ctl_t ctl;
static va_scratch_t sc;
static int16_t pool[POOL_WORDS] __attribute__((aligned(4)));
static va_voice_t vo[NV];
static va_partial_t part[NV * PER];
static int on[NV], held[NV], vnote[NV];
static unsigned age[NV], ages, clock, pedal;
static float L[VA_BLOCK], R[VA_BLOCK];
static va_mfx_t fx;
static int last_note = -1;

WEXPORT(va_w_patch) unsigned char *va_w_patch(void) { return (unsigned char *)&patch; }
WEXPORT(va_w_out) float *va_w_out(int ch) { return ch ? R : L; }
WEXPORT(va_w_block) int va_w_block(void) { return VA_BLOCK; }
WEXPORT(va_w_patch_bytes) int va_w_patch_bytes(void) { return VA_PATCH_BYTES; }

/* the control period in samples (the device's: 16) and a seed for the engine's random draws (0: leave it) */
WEXPORT(va_w_setup) void va_w_setup(int cr, unsigned seed)
{
    va_set_cr(cr);
    if (seed) va_seed(seed);
}

/* the tempo synced LFOs and MFX follow (the engine's: 120 until set) */
WEXPORT(va_w_tempo) void va_w_tempo(int bpm) { va_set_tempo((float)bpm); }

/* the patch written at va_w_patch(): its tables built, every voice stopped. -> words of tables, -1 not a VAP2 / VAP3 */
WEXPORT(va_w_load) int va_w_load(void)
{
    if (!memcmp(patch.magic, "VAP2", 4)) memset(patch.x, 0, sizeof patch.x);   /* (a VAP2: no MFX fields) */
    else if (memcmp(patch.magic, "VAP3", 4)) return -1;
    va_mfx_set(&fx, patch.x);
    va_mfx_reset(&fx);
    last_note = -1;
    if (va_voice_partials_needed(&patch) > PER) return -2;
    for (int k = 0; k < NV; k++) on[k] = 0;
    va_ctl_reset(&ctl);
    pedal = 0;
    clock = 0;
    return va_tables_build(&patch, pool, POOL_WORDS);
}

WEXPORT(va_w_note_on) void va_w_note_on(int note, int vel)
{
    int k, pick = -1;
    unsigned oldest = ~0u;
    for (k = 0; k < NV; k++) if (on[k] && held[k] && vnote[k] == note) { pick = k; break; }
    for (k = 0; k < NV && pick < 0; k++) if (!on[k]) pick = k;
    if (pick < 0) for (k = 0; k < NV; k++) if (age[k] < oldest) { oldest = age[k]; pick = k; }
    va_voice_init(&vo[pick], &patch, &ctl, &part[pick * PER]);
    vo[pick].width = 90.0f / 127.0f;            /* (MIX's WIDTH as the module has it at first) */
    vo[pick].spread = !patch.c[VC_MONO];
    va_voice_note_on(&vo[pick], note, vel, clock);
    on[pick] = held[pick] = 1;
    vnote[pick] = note;
    last_note = note;
    age[pick] = ++ages;
}

WEXPORT(va_w_note_off) void va_w_note_off(int note)
{
    for (int k = 0; k < NV; k++)
        if (on[k] && held[k] && vnote[k] == note) { va_voice_note_off(&vo[k], (int)pedal); held[k] = 0; }
}

WEXPORT(va_w_midi) void va_w_midi(int st, int d1, int d2)
{
    va_ctl_midi(&ctl, (uint32_t)st, (uint32_t)d1, (uint32_t)d2);
    if ((st & 0xF0) == 0xB0 && d1 == 64) {
        pedal = d2 >= 64;
        if (!pedal) for (int k = 0; k < NV; k++) if (on[k]) va_voice_pedal_up(&vo[k]);
    }
    if ((st & 0xF0) == 0xB0 && (d1 == 120 || d1 == 123))
        for (int k = 0; k < NV; k++) if (on[k] && held[k]) { va_voice_note_off(&vo[k], 0); held[k] = 0; }
}

/* every voice silenced at once (a new patch, the page hidden) */
WEXPORT(va_w_panic) void va_w_panic(void) { for (int k = 0; k < NV; k++) on[k] = held[k] = 0; va_mfx_reset(&fx); }

/* n frames (<= VA_BLOCK) of every sounding voice into va_w_out(0 / 1). -> the voices sounding */
WEXPORT(va_w_render) int va_w_render(int n)
{
    int live = 0;
    if (n > VA_BLOCK) n = VA_BLOCK;
    for (int i = 0; i < n; i++) L[i] = R[i] = 0.0f;
    for (int k = 0; k < NV; k++) {
        if (!on[k]) continue;
        va_voice_process(&vo[k], L, R, n, &sc);
        if (!held[k] && va_voice_done(&vo[k])) on[k] = 0; else live++;
    }
    if (patch.x[VX_MFX_TYPE])                   /* (always: its tail rings on after the voices) */
        va_mfx_run(&fx, L, R, n, last_note >= 0 ? 440.0f * va_exp2((float)(last_note - 69) / 12.0f) : 0.0f);
    clock += (unsigned)n;
    return live;
}
