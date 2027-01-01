/* SPDX-License-Identifier: GPL-3.0-only */
/* Korg MS-20 synth engine (1978 Rev 1 board set: KLM-127 with dual KORG35 filters, KLM-128, KLM-129).
 * Modeled from Korg's service manual schematics; see docs/MS20-CIRCUIT.md for part numbers and sources.
 *
 * Key architectural notes:
 *   - Pitch is Hz/V: 1 V at lowest C, 8 V at highest. VCO current is linear with CV via the SCALE resistors.
 *     Only modulation (FM knobs, MASTER TUNE, VCO 2 PITCH) is exponential (18 mV/oct).
 *   - Triggers are switch triggers (S-trig): +5 V idle, 0 V active (threshold 2.594 V: MS_VTRIG).
 *   - Dual KORG35 filters: Sallen-Key pair (3300 pF / 1000 pF) with transistor-resistors into a 58x amp
 *     with antiparallel feedback diodes. Diodes sit in the forward signal path, clipping both signal and
 *     resonance. High-pass injects at the 1000 pF ground end (6 dB/oct). Input signal voltage modulates
 *     transistor conductance, producing asymmetric resonance.
 *   - VCA is a single series transistor into an I-to-V amp with an 8.8 kHz roll-off. Closed below ~0.5 V EG2;
 *     INITIAL GAIN is diode-ORed with EG2 (D22 into the node EG2 feeds: the larger wins, not the sum).
 *   - EG1 normalled to VCOs is -5..0 V (OUT jack is 0..+5 V) and opens the optocoupler modulation VCA.
 *     EG2 peaks at 5.42 V (Q21) and opens 7.17 ms after its trigger (the C43 edge pulse that lets it retrigger
 *     through HOLD); EG1 at once. DELAY and HOLD are the Schmitt triggers on C39 / C42 as drawn (EG_R155, EG_C40).
 *     "Sample & Hold" is a track-and-hold (tracks while clock is high, holds while low).
 *
 * Runs internally at 88.2 kHz (2x oversampled) and decimates to 44.1 kHz via half-band FIR.
 * Plain C, single-precision float, no libm, no allocation. Shared between the FM-1 audio ISR and host tests
 * (tests/ms20_test.c). Float is used only here, never in the main loop. No Korg code. */
#ifndef MS20_H
#define MS20_H
#include <stdint.h>
/* FM1_HOT: the FM-1's build runs the render from RAM (hal/fm1_cc.h); elsewhere it is nothing. The compiler does not
 * inline across sections, so every helper of the render carries it too; ms20_knob and ms20_set_knob, which the main
 * loop uses as well, are inlined by force instead. */
#ifndef FM1_HOT
#define FM1_HOT
#endif
#ifndef FM1_HOTDATA
#define FM1_HOTDATA
#endif

#define MS_OUT_FS 44100.0f                          /* what ms20_render gives */
#define MS_FS 88200.0f                              /* what the voice runs at */
#define MS_NCABLE 8u
#define MS_VFS 2.5f                                 /* the volts at SIGNAL OUT that are +-1 in ms20_render's output */

/* ---- the patch: every value 0..127 (a knob's 0 .. 10; a four-way switch's position in the upper two bits), and for a
 * knob, f: sixteenths of a step past it (a pot turns smoothly; SEL held, flat20.c). A knob is p + f / 16, 0 .. 127 */
enum {
    P_V1WAVE, P_V1PW, P_V1SCALE, P_PORTA,           /* VCO 1: TRI SAW PULSE NOISE; pulse width; 32' 16' 8' 4'; portamento */
    P_V2WAVE, P_V2PITCH, P_V2SCALE, P_TUNE,         /* VCO 2: SAW SQR PULSE RING; pitch; 16' 8' 4' 2'; master tune */
    P_MIX1, P_MIX2, P_FM_MG, P_FM_EG,               /* the VCO mixer; frequency modulation by MG / T.EXT and EG1 / EXT */
    P_HP_CUT, P_HP_PEAK, P_HP_MG, P_HP_EG,          /* high-pass: cutoff, peak, cutoff modulation by MG / T.EXT and EG2 / EXT */
    P_LP_CUT, P_LP_PEAK, P_LP_MG, P_LP_EG,          /* low-pass: the same */
    P_MG_WAVE, P_MG_RATE, P_E1_DELAY, P_E1_ATK,     /* modulation generator; EG1 */
    P_E1_REL, P_E2_HOLD, P_E2_ATK, P_E2_DEC,
    P_E2_SUS, P_E2_REL, P_VOLUME, P_ESP_CV,         /* P_ESP_CV: the external signal processor's CV ADJUST */
    P_ESP_LEVEL, P_ESP_LOW, P_ESP_HIGH, P_ESP_THR,  /* its SIGNAL LEVEL, LOW CUT, HIGH CUT, THRESHOLD */
    MS_NPARAM
};

/* Patch panel outputs (in MS-20 volts). VCO 1 and VCO 2 don't exist on real hardware and are placed last. */
enum {
    SRC_NONE, SRC_KBD_CV, SRC_KBD_TRIG, SRC_MG_TRI, SRC_MG_RECT, SRC_EG1, SRC_EG1_REV, SRC_EG2_REV, SRC_SH, SRC_MVCA,
    SRC_WHITE, SRC_PINK, SRC_WHEEL, SRC_BUTTON, SRC_SIGNAL, SRC_PHONES, SRC_ESP_AMP, SRC_ESP_BPF, SRC_ESP_FV,
    SRC_ESP_ENV, SRC_ESP_TRIG, SRC_VCO1, SRC_VCO2, SRC_MIDI_CLK, MS_NSRC
};
/* Patch panel inputs. Plugging into an input breaks its internal normal regardless of the other end. LINE OUT is the
 * FM-1's (placed last): the lead from the synth to the mixer, which is what the FM-1 plays (USB and its jack). Normalled
 * to SIGNAL OUT, as an MS-20 is wired up; a plug in it takes whatever it carries to the mixer instead (ESP OUT, say). */
enum {
    DST_NONE, DST_TOTAL, DST_FREQ, DST_VCO_CV, DST_VCO2_CV, DST_EXT_IN, DST_HP_CUT, DST_LP_CUT, DST_GAIN, DST_TRIG,
    DST_EG1_TRIG, DST_SH_IN, DST_SH_CLOCK, DST_MVCA_IN, DST_MVCA_CTL, DST_ESP_IN, DST_LINE_OUT, DST_SYNC_OUT, MS_NDST
};

/* Unified jack numbering (cables can connect any two jacks): 0 = unconnected, 1..NSRC-1 = outputs, then inputs. */
#define MS_JACK_OUT(s) ((uint8_t)(s))
#define MS_JACK_IN(d) ((uint8_t)(MS_NSRC - 1 + (d)))
#define MS_NJACK (MS_NSRC + MS_NDST - 1)

typedef struct {
    uint8_t p[MS_NPARAM];
    uint8_t cable[MS_NCABLE][2];                    /* jack pairs (MS_JACK_*); {0,0} = empty, one 0 = dummy plug */
    char name[12];
    uint8_t f[MS_NPARAM];                           /* 0 .. MS_FINE - 1; 0 at 127 and on a switch (last: the 64 bytes
                                                       before it are the patch as it was before f) */
} ms20_patch_t;                                     /* 100 bytes */
#define MS_FINE 16u
#define MS_KNOB_MAX (127u * MS_FINE)
/* a knob in sixteenths of a step, 0 .. MS_KNOB_MAX; and the other way, clamped */
static inline __attribute__((always_inline)) uint32_t ms20_knob(const ms20_patch_t *pt, uint32_t i)
{
    uint32_t v = (uint32_t)pt->p[i] * MS_FINE + (pt->f[i] & (MS_FINE - 1u));
    return v > MS_KNOB_MAX ? MS_KNOB_MAX : v;
}
static inline __attribute__((always_inline)) void ms20_set_knob(ms20_patch_t *pt, uint32_t i, int32_t v)
{
    v = v < 0 ? 0 : v > (int32_t)MS_KNOB_MAX ? (int32_t)MS_KNOB_MAX : v;
    pt->p[i] = (uint8_t)((uint32_t)v / MS_FINE);
    pt->f[i] = (uint8_t)((uint32_t)v % MS_FINE);
}

typedef struct {                                    /* what the player does, held (ms20_render: every frame of a call the same) */
    int32_t note;                                   /* MIDI note * 256; 48 = the keyboard's lowest C, 1 V */
    uint32_t gate;                                  /* a key is down */
    int32_t wheel;                                  /* -127..127: -5 V .. +5 V */
    uint32_t button;                                /* the momentary switch (closes to ground) */
} ms20_ctl_t;
/* What the player does, a frame at a time (ms20_run takes one word a frame, so a key, the wheel or the switch moves at
 * the sample it was played at, whatever the call): the note * 256 (0 .. 32767: MIDI note 127 is 32512), the gate, the
 * switch, the wheel + 127 (0 .. 254) */
#define MS_FR_NOTE 0x7FFFu
#define MS_FR_GATE 0x8000u
#define MS_FR_BTN (1u << 16)
#define MS_FR_WSH 17u
static inline __attribute__((always_inline)) uint32_t ms20_frame(int32_t note, uint32_t gate, int32_t wheel, uint32_t button)
{
    note = note < 0 ? 0 : note > (int32_t)MS_FR_NOTE ? (int32_t)MS_FR_NOTE : note;
    wheel = wheel < -127 ? -127 : wheel > 127 ? 127 : wheel;
    return (uint32_t)note | (gate ? MS_FR_GATE : 0u) | (button ? MS_FR_BTN : 0u) | (uint32_t)(wheel + 127) << MS_FR_WSH;
}

#define MS_GLIDE_L2 (-0.00163218621f)              /* log2 (1 - 32 / 900) / 32: the knobs' glide a frame (ms20_run) */
typedef struct { float s1, s2, x, va, vb, e; } ms20_k35_t;   /* (ms20_k35; e: exp x, 1 at rest) */
typedef struct { float lg, lr, lql, lqs, le, lie, lig, lir, ler, hr, hk, fk, fir1, fq, fr2, fql, fqs; } ms20_espf_t;   /* ms20_esp_filters */
typedef struct { float r, ir, lr, tr; } ms_dr_t;  /* a diode's series resistance for ms_d1555t: r, 1/r, ln rho, ln rho + rho */
typedef struct { float ig, il, ul; ms_dr_t d; } eg_dlin_t;   /* (eg_dlin) */
/* what the render works out from the knobs and the sets for a block (ms20_render: its names), kept while they stand */
typedef struct {
    float porta, r_e1a, r_e1r, r_e2a, r_e2d, r_e2r, e1_ga, e1_rp, e2_go, e2_gc, sus, e2_kw, k_freq, k_mvca, k_vcf, be_hp, be_lp;
    float vol, vol_k, c1, c2, voff1, voff2, a_fm_mg, a_fm_eg, hp_base, lp_base, a_hp_mg, a_hp_eg, a_lp_mg, a_lp_eg, lv1, lv2;
    float esp_g, esp_k17, esp_vw, esp_kw, esp_adj;
    uint32_t pw;
    eg_dlin_t e1_dl, e2_dl;
    ms_dr_t esp_d4;
} ms20_bk_t;

/* the jacks joined, as the render uses them: for each set with an input on it, its constant part and its outputs' shares
 * (ms20_nets); the sets with one output are the first n1 (the render sums them in a loop of their own) */
typedef struct {
    uint8_t plug[MS_NDST];                          /* a plug is in this input */
    uint8_t net[MS_NDST];                           /* which set it is in */
    uint8_t npl, pl[MS_NDST];                       /* the inputs with a plug in them (their jv, a sample) */
    uint8_t onet[MS_NSRC];                          /* which set an output is in (255: none) */
    uint8_t nnet, n1, nout[MS_NCABLE * 2 + 1], o1[MS_NCABLE * 2 + 1], out[MS_NCABLE * 2 + 1][MS_NCABLE * 2];
    float c[MS_NCABLE * 2 + 1], w1[MS_NCABLE * 2 + 1], w[MS_NCABLE * 2 + 1][MS_NCABLE * 2];
} ms20_nets_t;
/* The three diode outputs (D11 KBD TRIG OUT, D14 MG OUT's rectangle, D1 ESP TRIG OUT; bits 1, 2, 4 of a state) and
 * the momentary switch (SW1 at its jack, a contact to ground: bit 8): a diode turning, or the switch, changes a jack's
 * resistance, so the shares of the set it is in and of no other. ms20_nets_mk works those sets out for every state of
 * the diodes and the switch whose jacks are patched (mask; 2^4 at most) when the patch changes, and a diode turning or
 * the switch pressed selects its state's (ms20_nets_sel), however often, at the sample it happens. What the sets were
 * made from (the cables, the knobs and contacts that set a jack's resistance) is kept, to see whether they are still
 * the patch's.
 * jnet, g, cr: each jack's set (255: none), its conductance (an output with its diode off; gd: on) and each set's
 * constant part before it is divided through, for the switched sets (row) to be summed again in the same order.
 * dvo, dj0, dsv: each diode's last solve (ms20_dout): its op-amp's volts and its set's volts without it (bit for bit),
 * and the jack's volts they gave; dok: which are good (none once the sets change); dr: each patched diode's resistance as
 * its solve sees it in each state, dr0 an empty jack's (ms20_dsolve, ms_d1555_r); rd: the patched diodes whose set
 * something reads (an input in it, or the wiper's: ms20_dlazy has the others) */
typedef struct {
    uint8_t ok, mask, cur, nrow, dok, rd;
    uint8_t cable[MS_NCABLE][2], kp[6], kf[6];
    uint32_t wheel;
    uint8_t dnet[3], dq[3], drow[3], row[4];
    uint8_t jnet[MS_NJACK];
    float g[MS_NJACK], gd[3], cr[MS_NCABLE * 2 + 1];
    float c[16][4], w[16][4][MS_NCABLE * 2], dw[16][3];
    uint32_t dvo[3], dj0[3];
    float dsv[3], cur_dw[3], cur_r_rd[3];
    const ms_dr_t *cur_dr[3];
    ms_dr_t dr[16][3], dr0[3];
} ms20_nsw_t;

#define MS_SCOPE_N 1024u
enum { MS_SCOPE_MIX = MS_NSRC, MS_SCOPE_HP, MS_SCOPE_LP };
typedef struct {
    uint32_t ph1, ph2, rng;
    float cv, sv[MS_NSRC];                          /* the keyboard's voltage after PORTAMENTO; the outputs' volts, last sample */
    float jv[MS_NDST];                              /* each plugged input's volts: what its cable's jacks settle at, at the end of
                                                       the render */
    float nv[MS_NCABLE * 2 + 1];                    /* each set's volts, this sample (MS_IN) */
    /* the envelope generators (EG_*): e1 EG1, 0 at rest .. 1 at the top (C38 from +10 V to 0 V); e2 EG2 (C40) in volts;
     * c39 DELAY's capacitor; c42 HOLD's capacitor; c43 the trigger's edge capacitor (Q22's collector less D28's anode) */
    float e1, e2, c39, c42, c43;
    /* gate1 / gate2: each EG's input triggered (Q20 / Q22 off); e1g IC19's output (EG1's attack); e2g EG2's gate after
     * HOLD and the edge pulse (IC23 to IC22 pin 3), e2nb its complement's state (IC23's Schmitt: R188's end); e2l Q21's
     * latch (IC23 pin 10 low: the attack); e2_st EG2's stage for the screen (1 attack, 2 decay, 3 release, 0 at rest) */
    uint8_t e2_st, gate1, gate2, e1g, e2g, e2nb, e2l, mg_up, esp_gate, esp_pos, esp_pk, ok, lamp;   /* esp_pk: PEAK (TR5) on */
    float mg, sh, pk, wheel, mvca;
    float kt13, kt17, kt18;                         /* the keyboard's trigger (KLM-127): IC13's output, C17, IC18's output (volts) */
    uint8_t kt_still, kt_sg;                        /* ... standing still (a sample changed none of the three, bit for bit) with
                                                       the keys as kt_sg: the next is the same, not worked out */
    float nz_z[3];                                  /* the noise generator's three one-pole states (TR2, C8, C6) */
    ms20_k35_t hp, lp;
    float hp_dc, lp_dc, vca_i, vca_c, vca_ib, vca_vbe, vca_w, vca_e, d22_i, out_lp, out_dc, line_dc;   /* vca_i: the current into IC11 (C35's); vca_c: Q19's emitter (C35's charge); vca_ib, vca_vbe: its base's current and Vbe; vca_w: its Vce over the rest point; vca_e: exp(-vca_w/VT); d22_i: D22's current (INITIAL GAIN); out_dc: C33's charge; line_dc: LINE OUT's coupling capacitor */
    float fm_x, fm_y, hp_t, lp_t, hp_t2, lp_t2;     /* kept between samples: the FM's exponential, the filters' tan(pi f / fs)
                                                       (ms20_k35's P1), and that over MS20_K35_R (its P2) */
    float hp_f, lp_f, vca_vx, mvca_c, mvca_g, d22_a, d22_g, d22_rg;   /* ... and what they were worked out from: the cutoffs'
                                                       octaves, the VCA's base drive (vca_ib, vca_vbe), the modulation VCA's
                                                       LED current (mvca_g, the cell's gain for it), D22's volts and its set's
                                                       conductance (d22_i; d22_rg: d22_r's): the same input, the same answer,
                                                       not worked out again */
    ms_dr_t d22_r;
    float sm[MS_NPARAM];                            /* the knobs, smoothed (0..1) */
    float kcor[MS_NPARAM];                          /* what a knob moved inside the next call takes off its glide's end (ms20_knob_at) */
    float ga[33];                                   /* the glide's a^m, m frames (ms20_glide) */
    float esp_v1, esp_c, esp_e[2], esp_fv[2], esp_t, esp_b;  /* esp_e: C1's volts and current (ms20_esp_env); esp_fv: the F-V low-pass's capacitors (ms20_esp_fv);  esp_v1: the first amplifier's output; esp_t: the F-V pulse (samples left); esp_b: last sample's band-passed signal */
    float esp_lc[4], esp_hc[4], esp_ic1;            /* LOW CUT's capacitors, volts and current each; HIGH CUT's one-poles (ms20_esp_lc, _hc); IC1b's output (TRIG) */
    float blk_k[4], blk_v[2];                       /* the block's knobs some constants were last worked out for (MG FREQUENCY and
                                                       WAVE FORM: the MG's steps, blk_v; the ESP's LOW CUT and HIGH CUT: espf) */
    ms20_espf_t espf;
    ms20_bk_t bk;                                   /* (the block's, from sm and the sets: bk_ok while they stand) */
    uint8_t bk_ok;
    uint16_t kraw[MS_NPARAM], kn;                   /* each knob in the patch when sm was last worked out, and the render's n then */
    uint32_t kmv[2];                                /* the knobs whose sm moved then (bit k of kmv[k / 32]) */
    float dec[64];                                  /* the decimator's history (two copies of 32) */
    uint32_t dec_i;
    ms20_nets_t nets;                               /* the jacks' sets as they are (ms20_nets_mk, _sel) */
    ms20_nsw_t nsw;
    /* the screen's scope: two signals, every scope_div-th sample at 88.2 kHz, in millivolts. scope_src[] (the main
     * loop sets them): 0 = off, a jack's output (SRC_*), or MS_SCOPE_MIX / _HP / _LP, the filters' inputs and outputs.
     * scope_trig (1 = VCO 1, 2 = VCO 2): where in the record that oscillator last began a cycle (scope_wrap[], the
     * newest at scope_wn - 1) and its phase step (scope_inc: a cycle is 2^32 / scope_inc samples), so the screen can
     * hold the picture still, as a scope's external trigger would */
    int16_t scope[2][MS_SCOPE_N];
    volatile uint32_t scope_w, scope_wn;
    uint32_t scope_wrap[8], scope_inc;
    uint16_t scope_div, scope_n;
    uint8_t scope_src[2], scope_trig;
    uint8_t v2q, v2w;                               /* VCO 2 not worked out (ms20_render: v2q), and its wave form then; v2i: */
    uint32_t v2i[3];                                /* ... the last sample's phase steps and VCO 1's pulse width */
    /* Audio sync output (Pocket Operator / Korg Volca) & MIDI clock */
    uint32_t midi_clk_rem;                          /* 88.2 kHz samples left in SRC_MIDI_CLK 2.5 ms low pulse (220 samples) */
    uint32_t sync_rem;                              /* 44.1 kHz frames left in Left-channel 2.5 ms sync pulse (110 frames) */
    uint32_t sync_mask;                             /* bit f (0..31) = 1 if frame f of last ms20_run call outputs sync pulse */
    float mg_midi_hz;                               /* incoming MIDI beat frequency (quarter-notes/sec); 0 = no clock */
    uint8_t sync_hi;                                /* DST_SYNC_OUT Schmitt trigger state (1 at rest >= 2.5 V) */
    volatile uint8_t sync_en;                       /* global SYNC OUT: 1 = ON: the left channel is SYNC OUT *, a jack normalled
                                                       to MIDI CLK * (flat20.c: ev_call); a cable in it overrides the normal */
    uint8_t sync_on;                                /* output flag for platform.c: Left channel carries sync this call */
    volatile uint8_t mg_peak;                       /* global MG PHASE: 0 = START (the downbeat begins a cycle), 1 = PEAK (it is the wave's top) */
    volatile uint8_t mg_midi_en;                    /* global MG CLOCK: 0 = FREE, 1 = MIDI */
} ms20_t;

/* ---- arithmetic without libm */
static inline FM1_HOT float ms_clamp(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

/* 2^x, relative error below 2e-7 (single precision, from -60 to 60), and rising. 2^f on 0 .. 1 is a polynomial of degree
 * 5 fitted for the least relative error there with 2^1 exact (so 2^x is continuous across the integers); it was the Taylor
 * series to degree 7: 7.5e-7 (0.0012 cents short of the octave as f -> 1), and two products and sums longer */
static inline FM1_HOT float ms_exp2(float x)
{
    union { float f; uint32_t u; } s;
    int32_t i;
    float f;
    x = ms_clamp(x, -60.f, 60.f);
    i = (int32_t)x;
    if ((float)i > x)
        i--;
    f = x - (float)i;
    s.u = (uint32_t)(i + 127) << 23;
    return s.f * (1.f + f * (0.693151739f + f * (0.240159272f + f * (0.0558186755f + f * (0.00899099586f + f * 0.00187931827f)))));
}

/* The knobs glide to their places (a detent would be a step otherwise): each frame a knob's smoothed value
 * keeps a^(1/32) of its way to where the patch has it (MS_GLIDE_L2: a = 1 - 32 / 900, so a call of 32 frames goes 32 / 900
 * of the way, as the glide has always gone a call; 20 ms to 1 / e). The render works out
 * a call's n frames at its start, in one: x + (want - x) (1 - a^n), the same as n frames one by one with
 * the knob where the patch has it all the call. A knob moved inside a call, at frame f (ms20_knob_at), from w0 to w1:
 * the frames before f went to w0, so the call ends (w1 - w0) (a^(n - f) - a^n) short of the one-by-one figure for w1 */
static inline FM1_HOT __attribute__((always_inline)) float ms20_glide(const ms20_t *s, uint32_t m)   /* a^m */
{
    return m <= 32u ? s->ga[m] : ms_exp2((float)m * MS_GLIDE_L2);   /* (a call of up to 32: the table, ms20_init) */
}
static inline FM1_HOT __attribute__((always_inline)) void ms20_knob_at(ms20_t *s, uint32_t i, uint32_t raw0, uint32_t raw1,
                                                                       uint32_t f, uint32_t n)
{
    float d = ((float)raw1 - (float)raw0) * (1.f / (float)MS_KNOB_MAX);
    s->kcor[i] -= d * (ms20_glide(s, n - f) - ms20_glide(s, n));
}

static inline FM1_HOT float ms_log2(float x)                /* x > 0: log2 x, absolute error below 2e-5 */
{
    union { float f; uint32_t u; } s;
    float e, t;
    s.f = x;
    e = (float)((int32_t)(s.u >> 23 & 255u) - 127);
    s.u = (s.u & 0x007fffffu) | 0x3f800000u;      /* the mantissa, 1 .. 2 */
    t = s.f - 1.f;
    return e + t * (1.44188f + t * (-0.7088652f + t * (0.4152456f + t * (-0.1935165f + t * 0.04526829f))));
}

static inline FM1_HOT float ms_tan(float x)                 /* 0 <= x < 1.4: Pade (5, 4), error below 1e-4 */
{
    float x2 = x * x;
    return x * (945.f - 105.f * x2 + x2 * x2) / (945.f - 420.f * x2 + 15.f * x2 * x2);
}

/* ---- Potentiometer tapers
 * "B" pots are linear. "A" pots (times, modulation intensities, VCO levels, VOLUME) use a standard
 * 15% midpoint audio taper (giving 0.17 s EG2 decay at 1.6, matching MS-20 mini measurements). */
static inline FM1_HOT float ms_taper(float v) { return (ms_exp2(v * 5.0048f) - 1.f) * (1.f / 31.11f); }
/* an RC's step a sample: the pot's `r_max` ohms at 10, `r_min` in series, a capacitor of `c` farads */
static inline FM1_HOT float ms_rc(float v, float r_max, float r_min, float c) { return 1.f / (1.f + (ms_taper(v) * r_max + r_min) * c * MS_FS); }
/* an intensity pot (100 k, A) whose wiper feeds a summing resistor of 100 k * `load`: what reaches the sum, of what a
 * wire in the pot's place would give. The load bends the taper further. */
static inline FM1_HOT float ms_amount(float v, float load) { float a = ms_taper(v); return a / (1.f + a * (1.f - a) / load); }
/* a level pot (100 k, A) fed from a source of `rs` (in units of 100 k), its wiper into the mixer's 100 k */
static inline FM1_HOT float ms_level(float v, float rs) { float a = ms_taper(v), p = a / (a + 1.f); return p / (rs + 1.f - a + p); }
/* PEAK (VR19 / VR22, 10 k B, with 2.2 k from its top to its wiper) into R106 5.6 k + R107 220: the part of the
 * filter's output that reaches the bottom of the 3300 p capacitor. 1 / 26.5 at 10. */
static inline FM1_HOT float ms20_peak(float v)
{
    float top = (1.f - v) * 10e3f, bot = v * 10e3f;
    top = top * 2.2e3f / (top + 2.2e3f);
    bot = bot * 5.82e3f / (bot + 5.82e3f);
    return bot / (top + bot + 1e-3f) * (220.f / 5820.f);
}

/* ---- the signal diodes. Every one in the MS-20 is a 1S1555 (the parts list, service manual p. 7: "1S-1555 x 33"; the
 * power supply's are 1S-1885). Toshiba's 1S1553-1S1555 data sheet, IF-VF at 25 C, read at 0.12 .. 3 mA: Is 3.1 nA,
 * n 1.74 (within 2 mV of the curve there). Most of them carry a few uA to a few hundred uA, under the curve's 0.1 mA:
 * the same law, taken on down (A: the sheet draws nothing lower). Used by D9 / D10, D20 / D21 (the KORG35s), D22, D14,
 * D1, D4 (the ESP), D11, D25, D28, D30, D27 / D31, D23 / D24, D2 / D3 (VCO 1's triangle) and the pitch-hold diode
 * before Q13. */
#define D1555_IS 3.11e-9f
#define D1555_NVT (1.739f * 0.02569f)               /* n VT at 25 C: 44.67 mV */
/* (a drop at a fixed current, nVT ln(1 + i / Is), is written out as a number where it is used: EG_VD28, KT_VD27 ..;
 * tests/ms20_test.c works each one out again from the curve) */

/* ---- the KORG35 filter.
 *
 *            R1            R2
 *   in o---/\/\/---+A----/\/\/---+B------[ buffer ]---[ amplifier: 1 + 270 k / 4.7 k, two diodes across the 270 k ]--+-- y
 *                  |             |                                                                                   |
 *                 === C1 3300 p === C2 1000 p                                                                        |
 *                  |             |                                                                                   |
 *                  F             o ground (low-pass)  /  the input (high-pass, `in` then grounded)                   |
 *                  +------------------------------------------- beta * y, by PEAK -----------------------------------+
 *
 * R1 and R2 are the chip's two transistors in reverse saturation: their resistance is set by the cutoff current, and
 * by the few millivolts of signal across them (g ~ exp(-v / VT)), which is why the KORG35 rings more on one half of
 * the wave than the other (Stinchcombe 2006, section 4).
 * Solved before the sample (trapezoidal, zero delay) for the diodes' voltage x = vd / nVT:
 *   vB = Rg (vd / Rf + 2 Is sinh x),   y = vB + vd,   and the network gives  (a - beta) vB - beta vd = c.
 * P1 = T / (2 R1 C1), P2 = T / (2 R2 C1); the self-oscillation is at tan(pi f / fs) = sqrt(P1 * 3.3 P2).
 * It is solved for vB's step from where C2's state puts it (s2, the low-pass; s2 + in, the high-pass), not for vB:
 * c holds s2 (1 + P1 + P2) / 3.3 P2, some 7 V at CUTOFF 0 against a step of nanovolts, and in floats that rounding
 * froze the filter (vB exactly on s2, so va on vB, every state fixed: a low-pass singing at 13 Hz stopped dead within
 * seconds, with either diode). The same equations, with the large terms taken out before they are formed. */
#ifndef MS20_K35_R
#define MS20_K35_R 1.5f                             /* R2 / R1. Not on the diagram (the chip's inside): docs/MS20-CIRCUIT.md */
#define MS20_K35_P 0.6742f                          /* sqrt(MS20_K35_R / 3.3): P1 = tan(pi f / fs) * this */
#endif
#ifndef MS20_K35_ASYM
#define MS20_K35_ASYM 1.0f                          /* how much of v / VT moves the transistors' conductance */
#endif
#ifndef MS20_K35_ITER
#define MS20_K35_ITER 2
#endif
#ifndef MS20_CUT_SPAN
#define MS20_CUT_SPAN 5.266f                        /* CUTOFF's octaves either side of 500 Hz (see the cutoffs, below) */
#endif
#define MS20_CUT_OCTV (MS20_CUT_SPAN * 0.31333f)    /* a volt through 100 k against CUTOFF's 15 V through 470 k */
/* The ESP's F-V pulse, in samples. C2 (12000 p) charges through R16 220 k and R23 22 k (from IC2 pin 14's pull-ups,
 * R27 + R32) until it reaches IC2 pin 9, which R17 2.2 M, R24 100 k and VR2 100 k B + R25 100 k (to IC2 pin 13, held low)
 * set: 0.19 ms with VR2 at 0, 0.31 ms at 100 k. VR2 is a factory trimmer, and the service manual's adjustment
 * procedure has no step for it. INFERRED: set so that at CV ADJUST 10 the converter gives the keyboard's own volts for
 * the same pitch at 8' (1 V for 130.81 Hz), the target the trimmer's range brackets (VR2 about 60 k). Two pulses a cycle,
 * 15 V each, through R36 / VR4 / R38 (11 k of 11.47 k): 2 * 15 * width * 11 / 11.47 = 1 / 130.81 V a hertz: 0.266 ms */
#define MS20_FV_W ((11.47f / 11.f) / (2.f * 15.f * 130.81f) * MS_FS)
/* the diodes across the 270 k (HP: D9 / D10; LP: D20 / D21) are 1S1555s: D1555_IS, D1555_NVT (Toshiba's curve). Small
 * signal they are 7.18 M across the 270 k (nVT / 2 Is): the amplifier's gain at rest is 1 + 260.2 k / 4.7 k, 56.4 */
#define K35_NVT D1555_NVT
#define K35_A (4.7e3f / 270e3f * D1555_NVT)         /* Rg / Rf * nVT:  4.7 k / 270 k, 7.777e-4 */
#define K35_B (D1555_IS * 4.7e3f)                   /* Is * Rg:        3.11 nA * 4.7 k, 1.4617e-5 */
#define K35_GAIN 58.447f                            /* 1 + 270 k / 4.7 k */

/* Newton on F(x) = al (vB(x) - s2p) - ga x - c, al = k / q2 + m: F and F' times q2 e (e = exp x, both positive) are
 * L (vB(x) e - s2p e) - q2 e (ga x + c) and L (A e + B (e^2 + 1)) - q2 ga e, L = k + m q2, sinh and cosh with no 1 / e
 * and al with no 1 / q2: a division an iteration, the same steps (the last step merges 1/D and 1/L into one division).
 * e is carried with x from step to step and from sample to sample: after a step d, e exp(-d), the exponential as a
 * series while |d| <= 1/4 (to d^5 / 120, by Horner: within 3.4e-7; past that, or with x at its stop, 2^(x log2 e)
 * again). So that the products' roundings do not wander, the second step's is worked out afresh at the first sample of
 * a block (fresh).
 * (Inline in both places: a call costs the FM-1 its registers saved and restored, and hp is then a constant) */
static inline FM1_HOT __attribute__((always_inline)) float ms20_k35(ms20_k35_t *f, float in, float P1, float P2, float beta, int hp, int fresh)
{
    float z1 = (hp ? f->va : in + f->va) * (-0.5f * MS20_K35_ASYM / 0.02585f);
    float z2 = (f->va + f->vb) * (-0.5f * MS20_K35_ASYM / 0.02585f);
    float p1, p2, q2, k, m, c, ga, L, la, lb, lc, lq, t, x = f->x, e = f->e, d = 0.f, s2p, dv, vb, y, va, w;
    int i;
    z1 = ms_clamp(z1, -1.f, 1.f);
    z2 = ms_clamp(z2, -1.f, 1.f);
    p1 = P1 * (1.f + z1 + 0.5f * z1 * z1);
    p2 = P2 * (1.f + z2 + 0.5f * z2 * z2);
    q2 = 3.3f * p2;                                 /* T / (2 R2 C2) */
    k = 1.f + p1 + p2;
    m = 1.f + p1 - beta;
    L = k + m * q2;                                 /* (a - beta) q2 */
    s2p = hp ? f->s2 + in : f->s2;                  /* (vB with no current in C2) */
    c = hp ? f->s1 - s2p * m : f->s1 + p1 * in - s2p * m;   /* c - al s2p */
    ga = beta * K35_NVT;
    la = L * K35_A - q2 * ga;                       /* F = e (la x - lc) + lb (e^2 - 1), F' = e la + lb (e^2 + 1) */
    lb = L * K35_B;
    lc = L * s2p + q2 * c;
    lq = 1e-9f * q2;                                /* (F' over 1e-9 at the least, as ever: it has been times q2 e) */
#pragma clang loop unroll(full)                     /* (unrolled: no loop, no test of i) */
    for (i = 0; i < MS20_K35_ITER; i++) {           /* Newton, from the last sample's answer */
        float be, F, D, de;
        if (i) {                                    /* (the step's exponential from the last: see above) */
            if (fresh || d > 0.25f || d < -0.25f) e = ms_exp2(x * 1.442695f);
            else { float g = -d; e *= 1.f + g * (1.f + g * (0.5f + g * (1.f / 6.f + g * (1.f / 24.f + g * (1.f / 120.f))))); }
        }
        be = lb * (e * e);
        F = e * (la * x - lc) + (be - lb);
        D = e * la + (be + lb);
        de = D > lq * e ? D : lq * e;
        if (i == MS20_K35_ITER - 1) {               /* last step: combine 1/de and 1/L into one division */
            float inv = 1.f / (de * L);
            d = ms_clamp(F * (L * inv), -4.f, 4.f);
            x -= d;
            t = (c + ga * x) * (de * inv);
        } else {
            d = ms_clamp(F / de, -4.f, 4.f);
            x -= d;
        }
    }
    if (x > 22.f || x < -22.f || d > 0.25f || d < -0.25f) {
        x = ms_clamp(x, -22.f, 22.f);
        f->e = ms_exp2(x * 1.442695f);
    } else {
        d = -d;
        f->e = e * (1.f + d * (1.f + d * (0.5f + d * (1.f / 6.f + d * (1.f / 24.f + d * (1.f / 120.f))))));
    }
    dv = q2 * t;                                    /* dv = (c + ga x) / al */
    vb = s2p + dv;
    y = vb + K35_NVT * x;
    va = vb + t;                                    /* (vB (1 + q2) - s2p) / q2 */
    w = va - beta * y;
    f->s1 = w + w - f->s1;
    f->s2 += dv + dv;                               /* 2 (vB - s2p) + s2 */
    f->va = va;
    f->vb = vb;
    f->x = x;
    return y;
}

/* ---- oscillators: a 32-bit phase, polyBLEP at the steps */
static inline FM1_HOT float ms_blep(uint32_t ph, uint32_t inc)   /* the correction around a step at phase 0 */
{
    if (ph < inc) {
        float t = (float)(ph >> 8) / (float)(inc >> 8);
        return t + t - t * t - 1.f;
    }
    if (ph > 0u - inc) {
        float t = ((float)(ph >> 8) - 16777216.f) / (float)(inc >> 8);
        return t * t + t + t + 1.f;
    }
    return 0.f;
}
static inline FM1_HOT float ms_saw(uint32_t ph, uint32_t inc)    /* -1..1, rising */
{
    return (float)(int32_t)(ph - 0x80000000u) * (1.f / 2147483648.f) - ms_blep(ph, inc);
}
static inline FM1_HOT float ms_pulse(uint32_t ph, uint32_t inc, uint32_t w)   /* high for the first w of the cycle */
{
    return (ph < w ? 1.f : -1.f) + ms_blep(ph, inc) - ms_blep(ph - w, inc);
}
static inline FM1_HOT float ms_noise(uint32_t *s)           /* white, -1..1 */
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return (float)(int32_t)*s * (1.f / 2147483648.f);
}

/* VCO 1 triangle: full-wave rectified sawtooth with diodes D2/D3 in series, flattening one peak around 0 V.
 * Table maps |saw| (0..3.84 V, 64 steps) to voltage after diode drop into 100 k: v + nVT ln(1 + v / (100 k Is)) = |saw|,
 * D2 / D3 1S1555s (D1555_IS, D1555_NVT; it was a 1N4148's law, Is 2.52 nA, n 1.752: 3.409 V at the top, now 3.424) */
static FM1_HOTDATA const float MS20_TRI[66] = {
    0.0000f, 0.0009f, 0.0039f, 0.0128f, 0.0322f, 0.0627f, 0.1013f, 0.1453f, 0.1927f, 0.2425f, 0.2939f, 0.3465f, 0.4001f,
    0.4544f, 0.5093f, 0.5647f, 0.6205f, 0.6766f, 0.7331f, 0.7897f, 0.8466f, 0.9037f, 0.9610f, 1.0184f, 1.0759f, 1.1336f,
    1.1914f, 1.2493f, 1.3072f, 1.3653f, 1.4234f, 1.4816f, 1.5399f, 1.5983f, 1.6567f, 1.7151f, 1.7736f, 1.8322f, 1.8908f,
    1.9494f, 2.0081f, 2.0668f, 2.1255f, 2.1843f, 2.2431f, 2.3020f, 2.3608f, 2.4197f, 2.4787f, 2.5376f, 2.5966f, 2.6556f,
    2.7146f, 2.7736f, 2.8327f, 2.8918f, 2.9509f, 3.0100f, 3.0691f, 3.1283f, 3.1874f, 3.2466f, 3.3058f, 3.3650f, 3.4242f,
    3.4242f};
/* The VCA's transistor (Q19, 2SC945, "C945 SELECTED", KLM-127). Its base resistor goes with its hFE rank: the table on
 * the schematic's page puts R124 1 M in for a Green or Blue Q19, R126 680 k for an Orange or Yellow one (the other is
 * not fitted). The colours read as the 2SC945's O / Y / GR / BL hFE classes, 70-140, 120-240, 200-400, 350-700 at 6 V,
 * 1 mA (A: no source ties Korg's colours to them; the names and their order are the same). Modelled: a Green part,
 * hFE (bF) 283, the middle of its class (200-400 is also NEC's own P class), so R124 1 M. Its reverse beta (bR) 5 and
 * Is 2e-14 A are A: no data sheet gives them.
 * EG2 (IC21's output, a TL081 follower) comes through R125 100 k to R122 1 M to ground: 0.909 of it behind 90.9 k,
 * then R124 to the base. The base current Ib: Vth = Ib (R124 + 90.9 k) + VT ln(1 + m Ib / Is), m = bF bR / (bF + bR + 1)
 * (Ebers-Moll: the base-emitter junction's current is m Ib while the emitter carries nothing). The table: log2 of Ib
 * in microamps, Vth 0 .. 10.24 V in steps of 0.04 (the VCA refines it with a Newton step). The knee: Vbe 0.45 .. 0.55 V.
 * With R126 (Orange, Yellow) and the same bR, Ib is 1.41 times as much (5.68 against 4.02 uA at EG2's peak, 5.42 V):
 * 2.5 dB louder, a reverse limit 5.11 V out of IC11 against 3.62 V; Korg's table says those parts need it, which reads as bR
 * going down with the rank about as much (A). */
#define VCA_BF 283.f                                /* Q19's hFE: GR, 200-400 (the geometric middle) */
#define VCA_BR 5.f                                  /* (A) */
#define VCA_RB 1e6f                                 /* R124 (Green / Blue); R126 680 k for Orange / Yellow, not fitted */
#define VCA_RTH (100e3f * 1e6f / 1.1e6f)            /* R125 || R122 */
#define VCA_RS (6200.f * 220.f / 6420.f)            /* R123 || R121, the collector's source */
#define VCA_R120 100e3f                             /* R120, Q19's emitter to ground */
#define VCA_LN1BF 0.0035273f                          /* ln(1 + 1 / bF): the rest point, -VT of it */
/* a 1S1555 in series with r, a volts across the two (a > 0): the diode's volts x, a - x = r Is (e^(x / nVT) - 1). Newton
 * from x's upper bound, nVT ln(1 + a / (r Is)) or a, the smaller (the right side is concave and falling: Newton comes
 * down to the root monotonically); four steps: the current within 0.01 % from 0.1 V to 25 V across 1 k .. 7 k (three,
 * from the log bound alone, gave a negative current at 0.2 .. 0.35 V, where the bound is past a). ms_d1555t's, past its
 * table */
static inline FM1_HOT float ms_d1555(float a, float r)
{
    float x = D1555_NVT * 0.6931472f * ms_log2(1.f + a / (r * D1555_IS)), e;
    uint32_t it;
    if (x > a) x = a;                               /* (the diode can have no more than all of a: under ~0.5 V the bound is past it) */
    for (it = 0; it < 4u; it++) {
        e = D1555_IS * ms_exp2(x * (1.442695f / D1555_NVT));
        x -= (a - x - r * (e - D1555_IS)) / (-1.f - r * e * (1.f / D1555_NVT));
    }
    return x;
}
/* The same without the solve. With u = x / nVT, al = a / nVT and rho = r Is / nVT the equation is al - u = rho (e^u - 1);
 * w = al + rho - u then has w e^w = rho e^(al + rho), so w is Lambert's W of that, and u = ln w - ln rho. W depends on
 * t = al + ln rho + rho alone, whatever r: one table for every diode, L(t) = ln W(e^t) (tools/gen_d1555.py: a cubic a
 * piece, Hermite's, t from -16 to 384; within 7.6e-6 of L as it is worked out here, in floats). The diode's volts come
 * within 0.38 uV of the root from 1 mV to 20 V across 1 ohm .. 2 M; ms_d1555's four steps are within 0.38 uV from 83 k
 * up, but 3 uV at 7 k, 8.8 uV at 1 k, 79 uV at 1 ohm, and the warm starts (a step or more from the last sample's
 * answer) were off by up to 8.8 uV in D4 and 1.4 mV in D25 / D30 where the node turned. Under t = -16 the diode carries
 * under 1.1e-7 of its own scale: x is a (within 5 nV); past the table (16 V and more across 7 k) the Newton.
 * ms_d1555_r: what the table wants of r, worked out where r is set (a block, the sets); ms_ln: a log to its last bit
 * (2e-6 at 1e-8) for it, ms_log2 and a Newton step on 2^y = x */
static FM1_HOTDATA const float MS20_LW[736] = {    /* ln W(e^t): t = -16 + k / 2 (k < 96), 32 + 4 (k - 96); c0 + s (c1 + s (c2 + s c3)) */
    -1.60000000e+1f, 4.99999940e-1f, -1.37071385e-8f, -3.02922709e-9f, -1.55000000e+1f, 4.99999911e-1f, -2.25992380e-8f,
    -4.99435249e-9f, -1.50000000e+1f, 4.99999851e-1f, -3.72598343e-8f, -8.23427904e-9f, -1.45000010e+1f, 4.99999762e-1f,
    -6.14310309e-8f, -1.35760079e-8f, -1.40000010e+1f, 4.99999583e-1f, -1.01282538e-7f, -2.23829701e-8f,
    -1.35000010e+1f, 4.99999315e-1f, -1.66986354e-7f, -3.69030779e-8f, -1.30000019e+1f, 4.99998868e-1f, -2.75313084e-7f,
    -6.08423179e-8f, -1.25000038e+1f, 4.99998122e-1f, -4.53912122e-7f, -1.00310487e-7f, -1.20000057e+1f, 4.99996930e-1f,
    -7.48368109e-7f, -1.65379845e-7f, -1.15000105e+1f, 4.99994934e-1f, -1.23383279e-6f, -2.72653892e-7f,
    -1.10000172e+1f, 4.99991655e-1f, -2.03419836e-6f, -4.49499368e-7f, -1.05000277e+1f, 4.99986231e-1f, -3.35369600e-6f,
    -7.41015128e-7f, -1.00000458e+1f, 4.99977291e-1f, -5.52895608e-6f, -1.22149913e-6f, -9.50007439e+0f, 4.99962568e-1f,
    -9.11474490e-6f, -2.01329090e-6f, -9.00012302e+0f, 4.99938309e-1f, -1.50250589e-5f, -3.31766978e-6f,
    -8.50020313e+0f, 4.99898314e-1f, -2.47650296e-5f, -5.46533374e-6f, -8.00033569e+0f, 4.99832392e-1f, -4.08113265e-5f,
    -8.99838233e-6f, -7.50055265e+0f, 4.99723762e-1f, -6.72340684e-5f, -1.48021172e-5f, -7.00091124e+0f, 4.99544889e-1f,
    -1.10707930e-4f, -2.43132927e-5f, -6.50150108e+0f, 4.99250531e-1f, -1.82140575e-4f, -3.98393058e-5f,
    -6.00247240e+0f, 4.98766720e-1f, -2.99254025e-4f, -6.50207148e-5f, -5.50407028e+0f, 4.97973174e-1f, -4.90564038e-4f,
    -1.05428931e-4f, -5.00669289e+0f, 4.96675760e-1f, -8.01212678e-4f, -1.69139224e-4f, -4.51098776e+0f, 4.94565904e-1f,
    -1.30070338e-3f, -2.66702002e-4f, -4.01798916e+0f, 4.91164386e-1f, -2.09097727e-3f, -4.09024855e-4f,
    -3.52932477e+0f, 4.85755354e-1f, -3.30883591e-3f, -6.00307190e-4f, -3.04747844e+0f, 4.77336764e-1f, -5.10753877e-3f,
    -8.22954113e-4f, -2.57607222e+0f, 4.64652836e-1f, -7.59105384e-3f, -1.01780239e-3f, -2.12002826e+0f, 4.46417302e-1f,
    -1.06821442e-2f, -1.08185143e-3f, -1.68537498e+0f, 4.21807468e-1f, -1.39779681e-2f, -9.19130340e-4f,
    -1.27846456e+0f, 3.91094148e-1f, -1.67707279e-2f, -5.32725244e-4f, -9.04673874e-1f, 3.55954528e-1f, -1.83692295e-2f,
    -5.47285163e-5f, -5.67143261e-1f, 3.19051862e-1f, -1.85055528e-2f, 3.48363654e-4f, -2.66248614e-1f, 2.83085853e-1f,
    -1.74258891e-2f, 5.88640163e-4f, 0.00000000e+0f, 2.50000000e-1f, -1.56336389e-2f, 6.73917937e-4f, 2.35040277e-1f,
    2.20754474e-1f, -1.35971084e-2f, 6.56752032e-4f, 4.42854404e-1f, 1.95530519e-1f, -1.16208512e-2f, 5.88893541e-4f,
    6.27352953e-1f, 1.74055487e-1f, -9.85322427e-3f, 5.04739175e-4f, 7.92059958e-1f, 1.55863270e-1f, -8.34041648e-3f,
    4.22404555e-4f, 9.40005243e-1f, 1.40449643e-1f, -7.07542943e-3f, 3.49503389e-4f, 1.07372892e+0f, 1.27347291e-1f,
    -6.02921704e-3f, 2.88066047e-4f, 1.19533503e+0f, 1.16153061e-1f, -5.16708009e-3f, 2.37579879e-4f, 1.30655861e+0f,
    1.06531642e-1f, -4.45607537e-3f, 1.96593392e-4f, 1.40883076e+0f, 9.82092693e-2f, -3.86771001e-3f, 1.63471355e-4f,
    1.50333583e+0f, 9.09642652e-2f, -3.37843061e-3f, 1.36707182e-4f, 1.59105837e+0f, 8.46175253e-2f, -2.96921283e-3f,
    1.15023817e-4f, 1.67282164e+0f, 7.90241659e-2f, -2.62485980e-3f, 9.73822607e-5f, 1.74931836e+0f, 7.40665942e-2f,
    -2.33328482e-3f, 8.29548007e-5f, 1.82113469e+0f, 6.96488917e-2f, -2.08487688e-3f, 7.10888635e-5f, 1.88876975e+0f,
    6.56924024e-2f, -1.87197630e-3f, 6.12720614e-5f, 1.95265150e+0f, 6.21322654e-2f, -1.68845512e-3f, 5.31022743e-5f,
    2.01314831e+0f, 5.89146614e-2f, -1.52938731e-3f, 4.62632524e-5f, 2.07058001e+0f, 5.59946783e-2f, -1.39079231e-3f,
    4.05054525e-5f, 2.12522435e+0f, 5.33346087e-2f, -1.26943563e-3f, 3.56310884e-5f, 2.17732501e+0f, 5.09026311e-2f,
    -1.16267393e-3f, 3.14826466e-5f, 2.22709656e+0f, 4.86717299e-2f, -1.06833491e-3f, 2.79340074e-5f, 2.27472782e+0f,
    4.66188639e-2f, -9.84623679e-4f, 2.48836586e-5f, 2.32038689e+0f, 4.47242670e-2f, -9.10048780e-4f, 2.22494527e-5f,
    2.36422348e+0f, 4.29709181e-2f, -8.43364396e-4f, 1.99645456e-5f, 2.40637088e+0f, 4.13440838e-2f, -7.83524883e-4f,
    1.79742729e-5f, 2.44694948e+0f, 3.98309566e-2f, -7.29648047e-4f, 1.62336892e-5f, 2.48606706e+0f, 3.84203605e-2f,
    -6.80986210e-4f, 1.47056599e-5f, 2.52382112e+0f, 3.71025056e-2f, -6.36902812e-4f, 1.33593558e-5f, 2.56030011e+0f,
    3.58687788e-2f, -5.96853672e-4f, 1.21690609e-5f, 2.59558415e+0f, 3.47115770e-2f, -5.60371438e-4f, 1.11132285e-5f,
    2.62974644e+0f, 3.36241759e-2f, -5.27053373e-4f, 1.01737269e-5f, 2.66285372e+0f, 3.26005891e-2f, -4.96551045e-4f,
    9.33523279e-6f, 2.69496727e+0f, 3.16354930e-2f, -4.68561746e-4f, 8.58474777e-6f, 2.72614264e+0f, 3.07241231e-2f,
    -4.42821911e-4f, 7.91119965e-6f, 2.75643182e+0f, 2.98622139e-2f, -4.19100950e-4f, 7.30512420e-6f, 2.78588223e+0f,
    2.90459264e-2f, -3.97196709e-4f, 6.75840010e-6f, 2.81453776e+0f, 2.82718092e-2f, -3.76931333e-4f, 6.26403789e-6f,
    2.84243894e+0f, 2.75367387e-2f, -3.58147925e-4f, 5.81599988e-6f, 2.86962342e+0f, 2.68378910e-2f, -3.40707687e-4f,
    5.40905558e-6f, 2.89612603e+0f, 2.61727013e-2f, -3.24487395e-4f, 5.03865840e-6f, 2.92197919e+0f, 2.55388431e-2f,
    -3.09377589e-4f, 4.70084660e-6f, 2.94721341e+0f, 2.49341913e-2f, -2.95280537e-4f, 4.39215637e-6f, 2.97185659e+0f,
    2.43568067e-2f, -2.82109017e-4f, 4.10955272e-6f, 2.99593544e+0f, 2.38049161e-2f, -2.69784796e-4f, 3.85036765e-6f,
    3.01947451e+0f, 2.32768971e-2f, -2.58237706e-4f, 3.61225102e-6f, 3.04249668e+0f, 2.27712598e-2f, -2.47404532e-4f,
    3.39312805e-6f, 3.06502390e+0f, 2.22866293e-2f, -2.37228422e-4f, 3.19116157e-6f, 3.08707666e+0f, 2.18217466e-2f,
    -2.27657889e-4f, 3.00472152e-6f, 3.10867357e+0f, 2.13754438e-2f, -2.18646412e-4f, 2.83235909e-6f, 3.12983322e+0f,
    2.09466480e-2f, -2.10151775e-4f, 2.67278278e-6f, 3.15057254e+0f, 2.05343645e-2f, -2.02135634e-4f, 2.52484006e-6f,
    3.17090726e+0f, 2.01376677e-2f, -1.94563137e-4f, 2.38749931e-6f, 3.19085264e+0f, 1.97557025e-2f, -1.87402489e-4f,
    2.25983626e-6f, 3.21042323e+0f, 1.93876773e-2f, -1.80624673e-4f, 2.14102056e-6f, 3.22963238e+0f, 1.90328509e-2f,
    -1.74203160e-4f, 2.03030572e-6f, 3.24849319e+0f, 1.86905358e-2f, -1.68113678e-4f, 1.92701873e-6f, 3.26701760e+0f,
    1.83600895e-2f, -1.62333919e-4f, 1.83055204e-6f, 3.28521705e+0f, 1.80409141e-2f, -1.56843467e-4f, 1.74035631e-6f,
    3.30310297e+0f, 1.77324470e-2f, -1.51623506e-4f, 1.65593440e-6f, 3.32068539e+0f, 1.74341686e-2f, -1.46656734e-4f,
    1.57683507e-6f, 3.33797455e+0f, 1.71455853e-2f, -1.41927172e-4f, 1.50264862e-6f, 3.35497952e+0f, 1.34929910e-1f,
    -8.73702951e-3f, 6.27432193e-4f, 3.48179984e+0f, 1.19338147e-1f, -6.87090913e-3f, 4.46808466e-4f, 3.59471393e+0f,
    1.06936760e-1f, -5.53999795e-3f, 3.29063507e-4f, 3.69643974e+0f, 9.68439505e-2f, -4.55868850e-3f, 2.49139586e-4f,
    3.78897429e+0f, 8.84739906e-2f, -3.81505862e-3f, 1.93038140e-4f, 3.87382627e+0f, 8.14229921e-2f, -3.23847122e-3f,
    1.52530672e-4f, 3.95216322e+0f, 7.54036382e-2f, -2.78261607e-3f, 1.22569225e-4f, 4.02490664e+0f, 7.02061132e-2f,
    -2.41613295e-3f, 9.99422846e-5f, 4.09279680e+0f, 6.56736791e-2f, -2.11718911e-3f, 8.25415918e-5f, 4.15643597e+0f,
    6.16869219e-2f, -1.87021377e-3f, 6.89448425e-5f, 4.21632147e+0f, 5.81533313e-2f, -1.66386552e-3f, 5.81691929e-5f,
    4.27286911e+0f, 5.50001077e-2f, -1.48972753e-3f, 4.95209097e-5f, 4.32642889e+0f, 5.21692149e-2f, -1.34144991e-3f,
    4.25009603e-5f, 4.37729931e+0f, 4.96138185e-2f, -1.21416955e-3f, 3.67442153e-5f, 4.42573547e+0f, 4.72957119e-2f,
    -1.10411283e-3f, 3.19793980e-5f, 4.47195911e+0f, 4.51834239e-2f, -1.00831501e-3f, 2.80021395e-5f, 4.51616240e+0f,
    4.32507992e-2f, -9.24421765e-4f, 2.46565105e-5f, 4.55851316e+0f, 4.14759256e-2f, -8.50544253e-4f, 2.18221539e-5f,
    4.59916067e+0f, 3.98403034e-2f, -7.85153243e-4f, 1.94051845e-5f, 4.63823509e+0f, 3.83282118e-2f, -7.27000006e-4f,
    1.73316366e-5f, 4.67585373e+0f, 3.69262099e-2f, -6.75056886e-4f, 1.55427169e-5f, 4.71212053e+0f, 3.56227234e-2f,
    -6.28472131e-4f, 1.39912900e-5f, 4.74712849e+0f, 3.44077535e-2f, -5.86534850e-4f, 1.26392742e-5f, 4.78096247e+0f,
    3.32726017e-2f, -5.48647949e-4f, 1.14556806e-5f, 4.81369781e+0f, 3.22096720e-2f, -5.14307292e-4f, 1.04151131e-5f,
    4.84540367e+0f, 3.12123019e-2f, -4.83084528e-4f, 9.49663627e-6f, 4.87614250e+0f, 3.02746240e-2f, -4.54613997e-4f,
    8.68287771e-6f, 4.90597105e+0f, 2.93914434e-2f, -4.28582134e-4f, 7.95934920e-6f, 4.93494177e+0f, 2.85581574e-2f,
    -4.04718594e-4f, 7.31389855e-6f, 4.96310282e+0f, 2.77706627e-2f, -3.82789556e-4f, 6.73628483e-6f, 4.99049711e+0f,
    2.70252917e-2f, -3.62591760e-4f, 6.21783602e-6f, 5.01716614e+0f, 2.63187625e-2f, -3.43947933e-4f, 5.75117474e-6f,
    5.04314661e+0f, 2.56481189e-2f, -3.26702953e-4f, 5.33000093e-6f, 5.06847334e+0f, 2.50107031e-2f, -3.10720468e-4f,
    4.94891037e-6f, 5.09317827e+0f, 2.44041085e-2f, -2.95880396e-4f, 4.60325145e-6f, 5.11729145e+0f, 2.38261577e-2f,
    -2.82076566e-4f, 4.28900421e-6f, 5.14083958e+0f, 2.32748725e-2f, -2.69214797e-4f, 4.00268436e-6f, 5.16384935e+0f,
    2.27484498e-2f, -2.57211446e-4f, 3.74125943e-6f, 5.18634415e+0f, 2.22452506e-2f, -2.45991891e-4f, 3.50208506e-6f,
    5.20834684e+0f, 2.17637736e-2f, -2.35489410e-4f, 3.28284546e-6f, 5.22987843e+0f, 2.13026442e-2f, -2.25644268e-4f,
    3.08150811e-6f, 5.25095844e+0f, 2.08605994e-2f, -2.16402797e-4f, 2.89628451e-6f, 5.27160597e+0f, 2.04364825e-2f,
    -2.07716701e-4f, 2.72559555e-6f, 5.29183722e+0f, 2.00292263e-2f, -1.99542410e-4f, 2.56804424e-6f, 5.31166935e+0f,
    1.96378455e-2f, -1.91840547e-4f, 2.42239207e-6f, 5.33111811e+0f, 1.92614309e-2f, -1.84575430e-4f, 2.28753743e-6f,
    5.35019684e+0f, 1.88991427e-2f, -1.77714683e-4f, 2.16249850e-6f, 5.36892080e+0f, 1.85502023e-2f, -1.71228894e-4f,
    2.04639946e-6f, 5.38730145e+0f, 1.82138830e-2f, -1.65091260e-4f, 1.93845585e-6f, 5.40535259e+0f, 1.78895164e-2f,
    -1.59277319e-4f, 1.83796465e-6f, 5.42308426e+0f, 1.75764747e-2f, -1.53764733e-4f, 1.74429408e-6f, 5.44050884e+0f,
    1.72741786e-2f, -1.48533043e-4f, 1.65687561e-6f, 5.45763636e+0f, 1.69820823e-2f, -1.43563520e-4f, 1.57519673e-6f,
    5.47447634e+0f, 1.66996811e-2f, -1.38838936e-4f, 1.49879429e-6f, 5.49103880e+0f, 1.64264999e-2f, -1.34343485e-4f,
    1.42724923e-6f, 5.50733232e+0f, 1.61620956e-2f, -1.30062603e-4f, 1.36018218e-6f, 5.52336550e+0f, 1.59060508e-2f,
    -1.25982842e-4f, 1.29724810e-6f, 5.53914690e+0f, 1.56579763e-2f, -1.22091835e-4f, 1.23813402e-6f, 5.55468416e+0f,
    1.54175069e-2f, -1.18378113e-4f, 1.18255446e-6f, 5.56998444e+0f, 1.51842982e-2f, -1.14831084e-4f, 1.13024930e-6f,
    5.58505487e+0f, 1.49580268e-2f, -1.11440917e-4f, 1.08098129e-6f, 5.59990263e+0f, 1.47383884e-2f, -1.08198517e-4f,
    1.03453306e-6f, 5.61453390e+0f, 1.45250950e-2f, -1.05095423e-4f, 9.90706098e-7f, 5.62895489e+0f, 1.43178757e-2f,
    -1.02123777e-4f, 9.49318007e-7f, 5.64317179e+0f, 1.41164763e-2f, -9.92762580e-5f, 9.10201720e-7f, 5.65718985e+0f,
    1.39206545e-2f, -9.65460640e-5f, 8.73203476e-7f, 5.67101479e+0f, 1.37301823e-2f, -9.39268357e-5f, 8.38182018e-7f,
    5.68465185e+0f, 1.35448426e-2f, -9.14126431e-5f, 8.05007062e-7f, 5.69810581e+0f, 1.33644324e-2f, -8.89979565e-5f,
    7.73558611e-7f, 5.71138239e+0f, 1.31887570e-2f, -8.66775954e-5f, 7.43725934e-7f, 5.72448492e+0f, 1.30176330e-2f,
    -8.44467140e-5f, 7.15406543e-7f, 5.73741913e+0f, 1.28508862e-2f, -8.23007649e-5f, 6.88505793e-7f, 5.75018835e+0f,
    1.26883499e-2f, -8.02355062e-5f, 6.62935975e-7f, 5.76279688e+0f, 1.25298677e-2f, -7.82469433e-5f, 6.38615859e-7f,
    5.77524948e+0f, 1.23752896e-2f, -7.63313219e-5f, 6.15470128e-7f, 5.78754902e+0f, 1.22244740e-2f, -7.44851277e-5f,
    5.93428638e-7f, 5.79969931e+0f, 1.20772840e-2f, -7.27050428e-5f, 5.72426472e-7f, 5.81170464e+0f, 1.19335912e-2f,
    -7.09879532e-5f, 5.52403094e-7f, 5.82356787e+0f, 1.17932726e-2f, -6.93309194e-5f, 5.33302170e-7f, 5.83529234e+0f,
    1.16562108e-2f, -6.77311837e-5f, 5.15071179e-7f, 5.84688139e+0f, 1.15222931e-2f, -6.61861268e-5f, 4.97661233e-7f,
    5.85833788e+0f, 1.13914143e-2f, -6.46932967e-5f, 4.81026632e-7f, 5.86966515e+0f, 1.12634702e-2f, -6.32503579e-5f,
    4.65124685e-7f, 5.88086557e+0f, 1.11383647e-2f, -6.18551203e-5f, 4.49915547e-7f, 5.89194250e+0f, 1.10160047e-2f,
    -6.05054993e-5f, 4.35361926e-7f, 5.90289879e+0f, 1.08963000e-2f, -5.91995340e-5f, 4.21428894e-7f, 5.91373634e+0f,
    1.07791647e-2f, -5.79353618e-5f, 4.08083707e-7f, 5.92445755e+0f, 1.06645180e-2f, -5.67112220e-5f, 3.95295729e-7f};
static inline FM1_HOT float ms_ln(float x) { float y = ms_log2(x); return (y + (x * ms_exp2(-y) - 1.f) * 1.442695f) * 0.6931472f; }
static inline FM1_HOT ms_dr_t ms_d1555_r(float r)
{
    ms_dr_t d;
    float rho = r * (D1555_IS / D1555_NVT);
    d.r = r;
    d.ir = 1.f / r;
    d.lr = ms_ln(rho);
    d.tr = d.lr + rho;
    return d;
}
static FM1_HOT __attribute__((noinline)) float ms_d1555n(float a, float r) { return ms_d1555(a, r); }   /* (past the table) */
static inline FM1_HOT __attribute__((always_inline)) float ms_d1555t(float a, const ms_dr_t *d)
{
    float t = a * (1.f / D1555_NVT) + d->tr, q, s;
    const float *c;
    if (t < -16.f) return a;
    if (t >= 380.f) return ms_d1555n(a, d->r);      /* (out of line: inline, the table's few steps; a call costs the FM-1
                                                       its registers saved and restored, a dozen of them) */
    q = t < 32.f ? t * 2.f + 32.f : t * 0.25f + 88.f;
    c = MS20_LW + 4 * (int32_t)q;
    s = q - (float)(int32_t)q;
    return D1555_NVT * (c[0] + s * (c[1] + s * (c[2] + s * c[3])) - d->lr);
}
#define MS_CUT_LO -6.47639374f
#define MS_CUT_HI 6.93464171f
#define MS_CUT_SC 9.54437861f
#define MS_CUT_TLO 2.00000003e-04f
#define MS_CUT_THI 2.57215162f
static FM1_HOTDATA const float MS20_CUT[512] = { /* tan(pi*g(f)/fs) on [MS_CUT_LO, MS_CUT_HI], 128 Hermite cubics */
    2.00000009e-4f, 1.45236345e-5f, 5.27062014e-7f, 1.32343478e-8f, 2.15063934e-4f, 1.56174610e-5f, 5.66750600e-7f,
    1.42305652e-8f, 2.31262369e-4f, 1.67936541e-5f, 6.09426706e-7f, 1.53017208e-8f, 2.48680764e-4f, 1.80584120e-5f,
    6.55315205e-7f, 1.64534431e-8f, 2.67410942e-4f, 1.94184031e-5f, 7.04657509e-7f, 1.76917911e-8f, 2.87551695e-4f,
    2.08807942e-5f, 7.57713565e-7f, 1.90232452e-8f, 3.09209223e-4f, 2.24532905e-5f, 8.14762529e-7f, 2.04548130e-8f,
    3.32497730e-4f, 2.41441794e-5f, 8.76104593e-7f, 2.19940013e-8f, 3.57540004e-4f, 2.59623721e-5f, 9.42062570e-7f,
    2.36488660e-8f, 3.84468090e-4f, 2.79174437e-5f, 1.01298338e-6f, 2.54281023e-8f, 4.13423957e-4f, 3.00196934e-5f,
    1.08923996e-6f, 2.73410521e-8f, 4.44560224e-4f, 3.22801970e-5f, 1.17123329e-6f, 2.93977003e-8f, 4.78041038e-4f,
    3.47108580e-5f, 1.25939437e-6f, 3.16088311e-8f, 5.14042913e-4f, 3.73244729e-5f, 1.35418634e-6f, 3.39859909e-8f,
    5.52755548e-4f, 4.01348043e-5f, 1.45610727e-6f, 3.65416142e-8f, 5.94382989e-4f, 4.31566441e-5f, 1.56569240e-6f,
    3.92890662e-8f, 6.39144622e-4f, 4.64058940e-5f, 1.68351676e-6f, 4.22426893e-8f, 6.87276304e-4f, 4.98996560e-5f,
    1.81019891e-6f, 4.54178917e-8f, 7.39031530e-4f, 5.36563093e-5f, 1.94640324e-6f, 4.88311755e-8f, 7.94683117e-4f,
    5.76956081e-5f, 2.09284372e-6f, 5.25003863e-8f, 8.54524027e-4f, 6.20387946e-5f, 2.25028793e-6f, 5.64445806e-8f,
    9.18869569e-4f, 6.67087079e-5f, 2.41956036e-6f, 6.06842363e-8f, 9.88058513e-4f, 7.17298753e-5f, 2.60154707e-6f,
    6.52413732e-8f, 1.06245524e-3f, 7.71286941e-5f, 2.79720052e-6f, 7.01395990e-8f, 1.14245119e-3f, 8.29335186e-5f,
    3.00754323e-6f, 7.54042802e-8f, 1.22846768e-3f, 8.91748132e-5f, 3.23367431e-6f, 8.10626233e-8f, 1.32095721e-3f,
    9.58853489e-5f, 3.47677428e-6f, 8.71438175e-8f, 1.42040651e-3f, 1.03100334e-4f, 3.73811167e-6f, 9.36792262e-8f,
    1.52733864e-3f, 1.10857596e-4f, 4.01904799e-6f, 1.00702458e-7f, 1.64231600e-3f, 1.19197801e-4f, 4.32104707e-6f,
    1.08249630e-7f, 1.76594313e-3f, 1.28164640e-4f, 4.64567893e-6f, 1.16359274e-7f, 1.89886976e-3f, 1.37805080e-4f,
    4.99463158e-6f, 1.25072901e-7f, 2.04179459e-3f, 1.48169565e-4f, 5.36971584e-6f, 1.34435041e-7f, 2.19546817e-3f,
    1.59312302e-4f, 5.77287665e-6f, 1.44493185e-7f, 2.36069784e-3f, 1.71291525e-4f, 6.20620131e-6f, 1.55298380e-7f,
    2.53835088e-3f, 1.84169825e-4f, 6.67193035e-6f, 1.66905309e-7f, 2.72935955e-3f, 1.98014401e-4f, 7.17246803e-6f,
    1.79372478e-7f, 2.93472596e-3f, 2.12897459e-4f, 7.71039413e-6f, 1.92762556e-7f, 3.15552647e-3f, 2.28896533e-4f,
    8.28847715e-6f, 2.07142676e-7f, 3.39291850e-3f, 2.46094918e-4f, 8.90968477e-6f, 2.22584347e-7f, 3.64814582e-3f,
    2.64582050e-4f, 9.57720204e-6f, 2.39164279e-7f, 3.92254442e-3f, 2.84453941e-4f, 1.02944423e-5f, 2.56964569e-7f,
    4.21754969e-3f, 3.05813708e-4f, 1.10650653e-5f, 2.76072655e-7f, 4.53470461e-3f, 3.28772061e-4f, 1.18929929e-5f,
    2.96582016e-7f, 4.87566600e-3f, 3.53447802e-4f, 1.27824287e-5f, 3.18592726e-7f, 5.24221500e-3f, 3.79968435e-4f,
    1.37378747e-5f, 3.42210910e-7f, 5.63626317e-3f, 4.08470805e-4f, 1.47641513e-5f, 3.67550456e-7f, 6.05986593e-3f,
    4.39101772e-4f, 1.58664207e-5f, 3.94731956e-7f, 6.51522866e-3f, 4.72018815e-4f, 1.70502099e-5f, 4.23884615e-7f,
    7.00472156e-3f, 5.07390883e-4f, 1.83214270e-5f, 4.55144999e-7f, 7.53088901e-3f, 5.45399147e-4f, 1.96863966e-5f,
    4.88659168e-7f, 8.09646305e-3f, 5.86237933e-4f, 2.11518764e-5f, 5.24581935e-7f, 8.70437734e-3f, 6.30115450e-4f,
    2.27250912e-5f, 5.63077379e-7f, 9.35778115e-3f, 6.77254866e-4f, 2.44137555e-5f, 6.04320064e-7f, 1.00600543e-2f,
    7.27895298e-4f, 2.62261092e-5f, 6.48494620e-7f, 1.08148241e-2f, 7.82293035e-4f, 2.81709490e-5f, 6.95796473e-7f,
    1.16259838e-2f, 8.40722292e-4f, 3.02576500e-5f, 7.46432590e-7f, 1.24977101e-2f, 9.03476903e-4f, 3.24962130e-5f,
    8.00620967e-7f, 1.34344846e-2f, 9.70871188e-4f, 3.48972972e-5f, 8.58592500e-7f, 1.44411111e-2f, 1.04324159e-3f,
    3.74722440e-5f, 9.20589514e-7f, 1.55227454e-2f, 1.12094788e-3f, 4.02331316e-5f, 9.86867917e-7f, 1.66849140e-2f,
    1.20437471e-3f, 4.31927983e-5f, 1.05769618e-6f, 1.79335382e-2f, 1.29393337e-3f, 4.63648903e-5f, 1.13335727e-6f,
    1.92749705e-2f, 1.39006320e-3f, 4.97639048e-5f, 1.21414587e-6f, 2.07160115e-2f, 1.49323349e-3f, 5.34052233e-5f,
    1.30037301e-6f, 2.22639497e-2f, 1.60394504e-3f, 5.73051584e-5f, 1.39236329e-6f, 2.39265934e-2f, 1.72273244e-3f,
    6.14809906e-5f, 1.49045547e-6f, 2.57122964e-2f, 1.85016578e-3f, 6.59510333e-5f, 1.59500394e-6f, 2.76300088e-2f,
    1.98685285e-3f, 7.07346408e-5f, 1.70637963e-6f, 2.96893027e-2f, 2.13344139e-3f, 7.58522947e-5f, 1.82496774e-6f,
    3.19004208e-2f, 2.29062070e-3f, 8.13256338e-5f, 1.95117150e-6f, 3.42743173e-2f, 2.45912559e-3f, 8.71774973e-5f,
    2.08541496e-6f, 3.68227065e-2f, 2.63973675e-3f, 9.34319978e-5f, 2.22813787e-6f, 3.95581052e-2f, 2.83328514e-3f,
    1.00114579e-4f, 2.37980430e-6f, 4.24938835e-2f, 3.04065389e-3f, 1.07252061e-4f, 2.54090310e-6f, 4.56443317e-2f,
    3.26278061e-3f, 1.14872724e-4f, 2.71195040e-6f, 4.90246974e-2f, 3.50066181e-3f, 1.23006423e-4f, 2.89349759e-6f,
    5.26512563e-2f, 3.75535525e-3f, 1.31684646e-4f, 3.08613585e-6f, 5.65413833e-2f, 4.02798317e-3f, 1.40940640e-4f,
    3.29050317e-6f, 6.07135966e-2f, 4.31973580e-3f, 1.50809588e-4f, 3.50730420e-6f, 6.51876479e-2f, 4.63187695e-3f,
    1.61328775e-4f, 3.73730927e-6f, 6.99845925e-2f, 4.96574631e-3f, 1.72537795e-4f, 3.98138718e-6f, 7.51268566e-2f,
    5.32276602e-3f, 1.84478835e-4f, 4.24052814e-6f, 8.06383416e-2f, 5.70444530e-3f, 1.97197049e-4f, 4.51586084e-6f,
    8.65445063e-2f, 6.11238694e-3f, 2.10740967e-4f, 4.80869903e-6f, 9.28724408e-2f, 6.54829480e-3f, 2.25163079e-4f,
    5.12059432e-6f, 9.96510163e-2f, 7.01398309e-3f, 2.40520472e-4f, 5.45337662e-6f, 1.06910974e-1f, 7.51138385e-3f,
    2.56875734e-4f, 5.80923961e-6f, 1.14685044e-1f, 8.04256368e-3f, 2.74298014e-4f, 6.19081584e-6f, 1.23008095e-1f,
    8.60973168e-3f, 2.92864308e-4f, 6.60130036e-6f, 1.31917298e-1f, 9.21526458e-3f, 3.12661199e-4f, 7.04455260e-6f,
    1.41452268e-1f, 9.86171979e-3f, 3.33786826e-4f, 7.52528240e-6f, 1.51655301e-1f, 1.05518699e-2f, 3.56353354e-4f,
    8.04922547e-6f, 1.62571564e-1f, 1.12887239e-2f, 3.80490208e-4f, 8.62338129e-6f, 1.74249411e-1f, 1.20755751e-2f,
    4.06347623e-4f, 9.25629774e-6f, 1.86740577e-1f, 1.29160387e-2f, 4.34101472e-4f, 9.95841310e-6f, 2.00100690e-1f,
    1.38141168e-2f, 4.63958859e-4f, 1.07424758e-5f, 2.14389503e-1f, 1.47742620e-2f, 4.96165012e-4f, 1.16240772e-5f,
    2.29671553e-1f, 1.58014651e-2f, 5.31011727e-4f, 1.26222667e-5f, 2.46016651e-1f, 1.69013552e-2f, 5.68847929e-4f,
    1.37603620e-5f, 2.63500601e-1f, 1.80803314e-2f, 6.10092073e-4f, 1.50669011e-5f, 2.82206118e-1f, 1.93457156e-2f,
    6.55248121e-4f, 1.65769270e-5f, 3.02223653e-1f, 2.07059439e-2f, 7.04924634e-4f, 1.83335287e-5f, 3.23652834e-1f,
    2.21707933e-2f, 7.59859220e-4f, 2.03898398e-5f, 3.46603900e-1f, 2.37516817e-2f, 8.20948160e-4f, 2.28116842e-5f,
    3.71199340e-1f, 2.54620127e-2f, 8.89284362e-4f, 2.56809581e-5f, 3.97576302e-1f, 2.73176245e-2f, 9.66205436e-4f,
    2.91001106e-5f, 4.25889254e-1f, 2.93373354e-2f, 1.05335505e-3f, 3.31981028e-5f, 4.56313133e-1f, 3.15436386e-2f,
    1.15276186e-3f, 3.81385653e-5f, 4.89047676e-1f, 3.39635797e-2f, 1.26694283e-3f, 4.41307784e-5f, 5.24322331e-1f,
    3.66298556e-2f, 1.39903906e-3f, 5.14448584e-5f, 5.62402666e-1f, 3.95822711e-2f, 1.55299716e-3f, 6.04329362e-5f,
    6.03598356e-1f, 4.28695641e-2f, 1.73381309e-3f, 7.15593123e-5f, 6.48273289e-1f, 4.65518683e-2f, 1.94786536e-3f,
    8.54434693e-5f, 6.96858466e-1f, 5.07039279e-2f, 2.20337557e-3f, 1.02922691e-4f, 7.49868691e-1f, 5.54194488e-2f,
    2.51105498e-3f, 1.25144972e-4f, 8.07924330e-1f, 6.08169921e-2f, 2.88502499e-3f, 1.53708737e-4f, 8.71780097e-1f,
    6.70481697e-2f, 3.34414886e-3f, 1.90877559e-4f, 9.42363262e-1f, 7.43090957e-2f, 3.91399674e-3f, 2.39917135e-4f,
    1.02082634e+0f, 8.28568414e-2f, 4.62979963e-3f, 3.05637164e-4f, 1.10861862e+0f, 9.30333585e-2f, 5.54098934e-3f,
    3.95286072e-4f, 1.20758820e+0f, 1.05301194e-1f, 6.71834918e-3f, 5.20074042e-4f, 1.32012784e+0f, 1.20298110e-1f,
    8.26558843e-3f, 6.97854150e-4f, 1.44938934e+0f, 1.38922855e-1f, 1.03386641e-2f, 9.58029937e-4f, 1.59960890e+0f,
    1.62474275e-1f, 1.31791793e-2f, 1.35094777e-3f, 1.77661335e+0f, 1.92885473e-1f, 1.71744879e-2f, 1.96682941e-3f,
    1.98864007e+0f, 2.33134940e-1f, 2.29709577e-2f, 2.97634420e-3f, 2.24772239e+0f, 2.88005888e-1f, 3.16992179e-2f,
    4.72418731e-3f};
static inline FM1_HOT __attribute__((always_inline)) float ms20_cut_t(float f)
{
    float q, s;
    const float *c;
    if (f <= MS_CUT_LO) return MS_CUT_TLO * MS20_K35_P;
    if (f >= MS_CUT_HI) return MS_CUT_THI * MS20_K35_P;
    q = (f - MS_CUT_LO) * MS_CUT_SC;
    c = MS20_CUT + 4 * (int32_t)q;
    s = q - (float)(int32_t)q;
    return (c[0] + s * (c[1] + s * (c[2] + s * c[3]))) * MS20_K35_P;
}
static FM1_HOTDATA const float MS20_MVCA[256] = { /* photocell gain on [0, 0.06] (32) + [0.06, 1.50] (32) Hermite cubics */
    0.00000000e+0f, 4.31752036e-4f, -2.74396851e-4f, 2.74396851e-4f, 4.31752036e-4f, 7.06148916e-4f, 1.88924052e-4f,
    -2.59542721e-5f, 1.30087079e-3f, 1.00613420e-3f, 1.14683891e-4f, -1.14736258e-5f, 2.41021533e-3f, 1.20108109e-3f,
    8.11013088e-5f, -6.54010773e-6f, 3.68585763e-3f, 1.34366343e-3f, 6.17812257e-5f, -4.23201982e-6f, 5.08707017e-3f,
    1.45452982e-3f, 4.92200670e-5f, -2.95866880e-6f, 6.58786157e-3f, 1.54409395e-3f, 4.04138846e-5f, -2.17990828e-6f,
    8.17018934e-3f, 1.61838194e-3f, 3.39139951e-5f, -1.66853113e-6f, 9.82081704e-3f, 1.68120442e-3f, 2.89328073e-5f,
    -1.31472143e-6f, 1.15296394e-2f, 1.73512578e-3f, 2.50044359e-5f, -1.05990830e-6f, 1.32887093e-2f, 1.78195501e-3f,
    2.18353834e-5f, -8.70456574e-7f, 1.50916297e-2f, 1.82301435e-3f, 1.92314837e-5f, -7.25903988e-7f, 1.69331487e-2f,
    1.85929961e-3f, 1.70591557e-5f, -6.13211000e-7f, 1.88088957e-2f, 1.89157831e-3f, 1.52234979e-5f, -5.23745314e-7f,
    2.07151733e-2f, 1.92045409e-3f, 1.36552608e-5f, -4.51606326e-7f, 2.26488300e-2f, 1.94640981e-3f, 1.23027457e-5f,
    -3.92649582e-7f, 2.46071499e-2f, 1.96983735e-3f, 1.11265945e-5f, -3.43895096e-7f, 2.65877713e-2f, 1.99105870e-3f,
    1.00963316e-5f, -3.03155872e-7f, 2.85886228e-2f, 2.01034197e-3f, 9.18800379e-6f, -2.68797891e-7f, 3.06078829e-2f,
    2.02791160e-3f, 8.38253345e-6f, -2.39580686e-7f, 3.26439366e-2f, 2.04395805e-3f, 7.66454741e-6f, -2.14549047e-7f,
    3.46953459e-2f, 2.05864338e-3f, 7.02152465e-6f, -1.92958041e-7f, 3.67608182e-2f, 2.07210751e-3f, 6.44317015e-6f,
    -1.74219934e-7f, 3.88391949e-2f, 2.08447129e-3f, 5.92094648e-6f, -1.57866154e-7f, 4.09294292e-2f, 2.09583947e-3f,
    5.44771683e-6f, -1.43519571e-7f, 4.30305712e-2f, 2.10630451e-3f, 5.01747127e-6f, -1.30873929e-7f, 4.51417640e-2f,
    2.11594673e-3f, 4.62511753e-6f, -1.19678603e-7f, 4.72622141e-2f, 2.12483783e-3f, 4.26631186e-6f, -1.09726855e-7f,
    4.93912101e-2f, 2.13304139e-3f, 3.93733080e-6f, -1.00847082e-7f, 5.15280887e-2f, 2.14061351e-3f, 3.63496224e-6f,
    -9.28958599e-8f, 5.36722429e-2f, 2.14760471e-3f, 3.35642540e-6f, -8.57526388e-8f, 5.58231175e-2f, 2.15406041e-3f,
    3.09929965e-6f, -7.93155124e-8f, 5.79801984e-2f, 5.18405028e-2f, 1.42427324e-3f, -5.02192765e-4f, 1.10742785e-1f,
    5.31824715e-2f, 2.79546512e-5f, -1.37326555e-4f, 1.63815886e-1f, 5.28264008e-2f, -3.63225758e-4f, -4.55526933e-5f,
    2.16233507e-1f, 5.19632921e-2f, -4.93896019e-4f, -1.39510948e-5f, 2.67688960e-1f, 5.09336479e-2f, -5.33588231e-4f,
    -1.29548710e-6f, 3.18087727e-1f, 4.98625822e-2f, -5.36579522e-4f, 4.12125974e-6f, 3.67417842e-1f, 4.88017872e-2f,
    -5.23811090e-4f, 6.42542363e-6f, 4.15702254e-1f, 4.77734432e-2f, -5.04341966e-4f, 7.28917348e-6f, 4.62978631e-1f,
    4.67866249e-2f, -4.82380419e-4f, 7.45859325e-6f, 5.09290338e-1f, 4.58442420e-2f, -4.59959236e-4f, 7.29001067e-6f,
    5.54681897e-1f, 4.49461937e-2f, -4.38068702e-4f, 6.96188727e-6f, 5.99196970e-1f, 4.40909415e-2f, -4.17175528e-4f,
    6.56637212e-6f, 6.42877340e-1f, 4.32762876e-2f, -3.97475698e-4f, 6.15171894e-6f, 6.85762286e-1f, 4.24997918e-2f,
    -3.79023346e-4f, 5.74306114e-6f, 7.27888823e-1f, 4.17589732e-2f, -3.61798651e-4f, 5.35304707e-6f, 7.69291341e-1f,
    4.10514362e-2f, -3.45744687e-4f, 4.98748204e-6f, 8.10002029e-1f, 4.03749086e-2f, -3.30787618e-4f, 4.64840650e-6f,
    8.50050807e-1f, 3.97272781e-2f, -3.16847611e-4f, 4.33581272e-6f, 8.89465570e-1f, 3.91065925e-2f, -3.03845096e-4f,
    4.04861066e-6f, 9.28272367e-1f, 3.85110490e-2f, -2.91703822e-4f, 3.78518575e-6f, 9.66495454e-1f, 3.79389971e-2f,
    -2.80352484e-4f, 3.54370923e-6f, 1.00415766e+0f, 3.73889208e-2f, -2.69725191e-4f, 3.32231730e-6f, 1.04128015e+0f,
    3.68594378e-2f, -2.59761728e-4f, 3.11920621e-6f, 1.07788301e+0f, 3.63492742e-2f, -2.50407262e-4f, 2.93268317e-6f,
    1.11398482e+0f, 3.58572565e-2f, -2.41612070e-4f, 2.76118681e-6f, 1.14960313e+0f, 3.53823155e-2f, -2.33331084e-4f,
    2.60329421e-6f, 1.18475473e+0f, 3.49234641e-2f, -2.25523545e-4f, 2.45771730e-6f, 1.21945512e+0f, 3.44797894e-2f,
    -2.18152520e-4f, 2.32329671e-6f, 1.25371909e+0f, 3.40504535e-2f, -2.11184553e-4f, 2.19898993e-6f, 1.28756058e+0f,
    3.36346813e-2f, -2.04589334e-4f, 2.08386314e-6f, 1.32099283e+0f, 3.32317539e-2f, -1.98339330e-4f, 1.97707823e-6f,
    1.35402811e+0f, 3.28410082e-2f, -1.92409556e-4f, 1.87788476e-6f};
static inline FM1_HOT __attribute__((always_inline)) float ms20_mvca_g(float x)
{
    float q, s;
    const float *c;
    if (x <= 1e-6f) return 0.f;
    q = x < 0.06f ? x * (32.f / 0.06f) : 32.f + (x - 0.06f) * (32.f / 1.44f);
    c = MS20_MVCA + 4 * (int32_t)q;
    s = q - (float)(int32_t)q;
    return c[0] + s * (c[1] + s * (c[2] + s * c[3]));
}
/* VCA base equation solved via MS20_LW (Lambert W): rho = (RB + RTH) * (Is / M) / VT = 1.723850e-7 */
#define VCA_LRHO (-15.57353563f)
#define VCA_TR (-15.57353546f)

/* ---- the noise generator (KLM-128, NOISE GENERATOR, top left of the diagram)
 * +15 V -> R31 100 k -> C5 10 uF / 16 V to ground -> R32 1 M -> TR3 (2SC644R): its emitter-base junction held in reverse
 * breakdown, its base on ground, its collector free. The breakdown current, a few microamps, is the noise. C6 1 uF / 50 V
 * puts it into the base of TR2 (2SC1685): R34 4.7 k from +15 V to its collector, R33 2.2 M || C7 47 p from its collector
 * back to its base (shunt feedback, which also sets its bias). C8 10 uF / 16 V takes the collector through R36 10 k into
 * IC4's virtual ground (pins 5-7, 1/2 4558); VR3 100 k (trimmer, its wiper on the output) is the feedback. Pin 7 is
 * W.NOISE (J25, through R37 1 k, "5 V p-p"), VCO 1's NOISE, and the pink filter's input (R35 6.8 k).
 *
 * TR2's bias, with hFE = h. The parts list gives the rank: "2SC-1685S" (and "2SC-644R"); Matsushita's 2SC1684/1685 data
 * sheet classes S as hFE1 290 .. 460 (10 V, 2 mA):
 *   (15 - Vc) / R34 = (h + 1)(Vc - Vbe) / R33   ->   Vc = 8.70 V, Ic = 1.34 mA, gm = Ic / VT = 51.7 mS, r_pi = h / gm = 7.06 k
 * and C_pi = gm / (2 pi fT) - Cob = 51.3 p (the sheet: fT 150 MHz, Cob 3.5 pF typical). Small signal, the noise as a
 * current i into the base (R32 1 M to C5, an AC ground, in parallel with it; C6 in series), the collector loaded by R34 and
 * R36 (C8 a short, R36 on a virtual ground):
 *   Vc / i = (Yf - gm) / (Yf (GL + g_pi + gm) + GL g_pi),   Yf = 1/R33 + s (C7 + Cob),   GL = 1/R34 + 1/R36,
 *   g_pi = 1/r_pi + 1/R32 + s C_pi
 * Its loop gain is small: T = h (R34 || R36) / R33 = 0.53, so the gain is not R33 (2.2 M) but 757 k, and its pole not at
 * 1 / (2 pi R33 C7) = 1.54 kHz but (1 + T) / T times that, 4.10 kHz. (Its zero, gm / (C7 + Cob), and C_pi's second pole,
 * both about 163 MHz, are past TR2's fT, 150 MHz, where this model of it ends; below 20 kHz they move it by under
 * 0.01 dB: left out.) IC4 turns R36's current into volts: -VR3 / R36, flat in the audio band (a 4558's 3 MHz over a
 * noise gain of at most 11).
 * Below the audio band: C8 into R36 + the stage's output resistance (R34 || (R33 + r_pi') / (1 + gm r_pi') = 2.65 k,
 * r_pi' = r_pi || R32): 1.26 Hz; C6 into R32 + the stage's input resistance (r_pi || R33 / (1 + gm (R34 || R36)) =
 * 4.61 k): 0.158 Hz. Each a first-order high-pass; taken one after another their product is the circuit's within
 * 0.002 dB from 5 Hz up.
 * ASSUMED (docs/MS20-CIRCUIT.md, A): TR3's noise is a white current (the shot noise of the avalanche current, flat
 * through the audio band) from a junction whose own resistance is high against the 4.6 k it drives; the diagram gives
 * it no spectrum. hFE: where in the S rank's 290 .. 460 this unit's TR2 sits: 365, the geometric middle (the pole:
 * 4.79 kHz at 290, 3.55 kHz at 460). Vbe 0.65 V (0.6 .. 0.7 V moves Ic by 0.7 %). TR2's output resistance (the sheet
 * gives no hoe): none.
 * Digital: three one-pole filters, trapezoidal (prewarped at each pole), on the white source; against the circuit's
 * pole the response is within 0.06 dB to 6.3 kHz, then under it by 0.27 dB at 10 kHz, 0.90 at 16 kHz, 1.56 at 20 kHz
 * (the bilinear transform's squeeze toward 44.1 kHz). VR3 is the factory's: it is set so W.NOISE is 5 V p-p, which
 * FLAT-20 has always read as the peaks of the sum of two uniform sources, +-2.5 V: an rms of 5 / (2 sqrt 6) = 1.02 V.
 * The low-pass's power for white input is k / (1 + k) (k = tan(pi fp / fs)); the source is scaled by its inverse, so
 * the rms stays 1.02 V (the two high-passes take 0.03 % of the power: ignored).
 * The pink filter after it: R35 6.8 k into IC4 (pins 1-3) with R28 220 k || C2 0.022 uF: R28 / R35 = 32.35 below
 * 1 / (2 pi R28 C2) = 32.9 Hz, the same kind of trapezoidal one-pole (nz_gk). */
#define NZ_R32 1e6f
#define NZ_C6 1e-6f
#define NZ_R33 2.2e6f
#define NZ_C7 47e-12f
#define NZ_R34 4.7e3f
#define NZ_C8 10e-6f
#define NZ_R36 10e3f
#define NZ_H 365.f                                  /* 2SC1685S hFE: sqrt(290 * 460), the S rank (A: where in it) */
#define NZ_FT 150e6f                                /* 2SC1685 fT, typical */
#define NZ_COB 3.5e-12f                             /* 2SC1685 Cob, typical (10 V) */
#define NZ_VBE 0.65f                                /* (A) */
#define NZ_R35 6.8e3f
#define NZ_R28 220e3f
#define NZ_C2 0.022e-6f
/* Pole coefficients and level scaling derived from NZ_R32..NZ_C2 above (verified by tools/gen_luts.py --check).
 * A sample of it, volts at IC4 pin 7: white -> TR2's pole -> C8 -> C6 (all linear, so their order is no matter) */
#define NZ_GP 1.28318029e-01f                       /* TR2 low-pass pole: k / (1 + k) */
#define NZ_G8 4.48137609e-05f                       /* C8 high-pass pole */
#define NZ_G6 5.64290617e-06f                       /* C6 high-pass pole */
#define NZ_G  3.48952387e+00f                       /* noise level scaling (5 V p-p rms) */
#define NZ_GK 1.16989768e-03f                       /* pink filter pole */
static inline FM1_HOT float ms20_noise(ms20_t *s)
{
    uint32_t r = s->rng;
    int32_t a, b;
    float x, v, y;
    float *z = s->nz_z;
    r ^= r << 13; r ^= r >> 17; r ^= r << 5; a = (int32_t)r;
    r ^= r << 13; r ^= r >> 17; r ^= r << 5; b = (int32_t)r;
    s->rng = r;
    x = (float)((a >> 1) + (b >> 1)) * (NZ_G * (2.f / 2147483648.f));
    v = (x - z[0]) * NZ_GP; y = v + z[0]; z[0] = y + v;           /* low-pass, TR2 */
    v = (y - z[1]) * NZ_G8; x = v + z[1]; z[1] = x + v; y -= x;   /* high-pass, C8 */
    v = (y - z[2]) * NZ_G6; x = v + z[2]; z[2] = x + v;           /* high-pass, C6 */
    return y - x;
}

/* ---- The keyboard's trigger (KLM-127). The key contacts put +15 V on a tap of the ladder (403 / 427 / 61.9 k, 6.8 k at
 * its foot; the highest key closed wins, since it holds its tap at +15 V); the ladder's top (VR4 100 k B + R33 68 k to
 * ground, R34 2.94 k / R35 4.27 k into IC4, the KBD CV's follower) is at 0 V with no key and at KBD CV x (R34 + R35) /
 * R35 = 1.69 V (the lowest C) .. 13.5 V (the highest) with one.
 *  - IC13 (1/2 4558) compares it (through R141 100 k, pin 2) with R88 33 k / R87 1 k off +15 V (pin 3): 0.441 V. No
 *    key: its output is high; any key: low. There is no hysteresis and no RC before it: it follows the contacts. A
 *    second key while one is held moves the ladder from one key's voltage to another's, never under 0.441 V, so IC13
 *    does not move: the MS-20 does not trigger again on legato.
 *  - IC13's output, through R85 1 M, charges C17 0.01 uF, which IC18 (the other 1/2 4558, pin 6 on ground) reads through
 *    R84 1 M with R83 10 M from its output (pin 7) to pin 5: a comparator with hysteresis. Pin 5 is C17 x 10 / 11 +
 *    IC18's output x 1 / 11, so it turns at C17 = -IC18 / 10: -1.35 V on the way down, +1.35 V on the way back.
 *    C17 sees R85 to IC13 and R84 + R83 (11 M) to IC18: tau = C17 (R85 || 11 M) = 9.17 ms, toward (11 IC13 + IC18) / 12.
 *    From rest (+13.5 V) after a key: toward -11.25 V, across -1.35 V after tau ln(24.75 / 9.9) = tau ln 2.5 = 8.40 ms;
 *    the same after the key is let go (the circuit is symmetric). The output swing cancels out of that (any +-V gives
 *    ln 2.5): R85, R83, R84 and C17 alone set it. A key shorter than that never triggers; a gap shorter than that
 *    between two keys does not end the trigger (no retrigger).
 *  - IC18's output: through D11 (1S1555) and R82 4.3 k / R81 2.7 k to TRIG OUT (J32): 13.5 V less D11's drop at the
 *    current it carries (1.84 mA open: 0.594 V), x 2.7 / 7.0 = 4.98 V behind 1.66 k idle, solved with whatever is
 *    patched (ms20_dout, as D14 and D1); with a key D11 is off and J32 is R81 2.7 k to ground, 0 V. Through R80 100 k to
 *    EXT TRIG IN's (J27) switch, so with nothing in J27 its tip, and EG1 TRIG IN's (J20) with nothing in that, is R80's
 *    end: each EG's input (R193 / R158 220 k from +15 V, D31 / D24 to the jack, D27 / D23, R187 / R157 100 k, R186 /
 *    R156 33 k into Q22 / Q20) turns at 2.594 V on the jack (MS_VTRIG), where its diode carries 34.8 uA into R80
 *    (KT_IEG): the EGs are triggered while IC18 is under 2.594 - n x 100 k x 34.8 uA, n the EG inputs on the node:
 *    -4.37 V with both, -0.89 V with a plug in EG1 TRIG IN.
 *  - IC18 also lights LED2 (R89 4.7 k from +15 V, LED2 to IC18): the panel's TRIG lamp, lit while IC18 is low (at
 *    rest IC18's +13.5 V leaves 1.5 V across LED2 and R89, under a LED's drop: dark).
 *  - The pitch: IC13's output, through R86 47 k and a diode into Q13's base (R133 100 k to its emitter, which R134 4.7 k
 *    to ground and R132 6.8 k to -15 V hold at -6.13 V), turns Q13 on while it is high; Q13's collector takes the gate
 *    of Q23 (K30A) down and C6 holds. Q13 turns on (Vbe 0.65 V, A) with IC13's output above -6.13 + 0.65 + the diode
 *    + 47 k x 0.65 / 100 k; the diode then carries R133's 6.5 uA: 0.342 V (a 1S1555: the scan gives it no designator, and
 *    every signal diode on the parts list is one): -4.83 V (KT_Q13). So C6 follows the keys at once and holds at once; the trigger comes 8.4 ms after, when the pitch has
 *    settled. (Q16, C21, C19, Q15 / Q14, D12 / D13 also turn Q13 on, briefly, at any step of the ladder's voltage:
 *    not modelled, see docs/MS20-CIRCUIT.md.)
 * The 4558's swing: +-13.5 V (A: NJM4558, +-13 V typ. into 2 k, +-14 V into 10 k, at +-15 V); its slew: 1 V/us typ. */
#define KT_VSAT 13.5f
#define KT_SLEW (1e6f / MS_FS)                      /* 1 V/us: 11.3 V a sample */
#define KT_LADDER ((2.94e3f + 4.27e3f) / 4.27e3f)   /* R34, R35: the ladder's volts a KBD CV volt */
#define KT_VREF (15.f * 1e3f / (33e3f + 1e3f))      /* R88 33 k, R87 1 k: IC13 pin 3, 0.441 V */
#define KT_R85 1e6f
#define KT_R84 1e6f
#define KT_R83 10e6f
#define KT_C17 0.01e-6f
#define KT_VBE 0.65f                                /* a 2SC1685's Vbe where it comes on (Q22, Q20, Q13, the ESP's TR5; A: the
                                                       Matsushita sheet has no VBE figure or curve) */
/* A trigger input (EG2: R193 220 k from +15 V, D31 to the jack, D27, R187 100 k, R186 33 k into Q22's base; EG1: R158,
 * D24, D23, R157, R156, Q20): with the jack low D31 takes R193's current and Q22 is off (the EG is triggered); Q22
 * comes on as its base reaches Vbe, i.e. with D27's cathode at Vbe (R187 + R186) / R186 = 2.620 V and R186's 19.7 uA
 * through D27 (0.391 V: D27's anode, D31's, at 3.011 V); R193 brings (15 - 3.011) / 220 k = 54.5 uA, so D31 carries
 * the other 34.8 uA (KT_IEG) and drops 0.416 V: the jack at 3.011 - 0.416 = 2.594 V. D27 and D31 are 1S1555s at those
 * currents (Toshiba's curve, D1555_IS / D1555_NVT): their drops differ by 25 mV and do not cancel. */
#define KT_VD27 0.3911f                             /* D27 (D23) at Vbe / R186, 19.7 uA */
#define KT_VD31 0.4165f                             /* D31 (D24) at KT_IEG, 34.8 uA */
#define KT_VB27 (KT_VBE * (100e3f + 33e3f) / 33e3f + KT_VD27)   /* D27's anode at the turn: 3.011 V */
#define MS_VTRIG (KT_VB27 - KT_VD31)                /* 2.594 V */
#define KT_R82 4.3e3f
#define KT_R81 2.7e3f
#define KT_K81 (KT_R81 / (KT_R82 + KT_R81))
#define KT_VDQ13 0.3416f                            /* the pitch-hold diode (a 1S1555, unlabelled) at R133's 6.5 uA */
#define KT_Q13 (-15.f * 4.7e3f / (6.8e3f + 4.7e3f) + KT_VBE + KT_VDQ13 + 47e3f * KT_VBE / 100e3f)   /* R134, R132, R86, R133: -4.83 V */
#define KT_IEG ((15.f - KT_VB27) / 220e3f - KT_VBE / 33e3f)   /* R193, R186 (EG1: R158, R156): D31's current at the turn, 34.8 uA */
#define KT_TH2 (MS_VTRIG - 2.f * 100e3f * KT_IEG)   /* R80: both EGs on the node */
#define KT_TH1 (MS_VTRIG - 100e3f * KT_IEG)         /* R80: EG2 alone (a plug in EG1 TRIG IN) */

/* ---- The envelope generators (KLM-127). "+" on this board is +15 V (IC16, 7815); the CMOS (IC19, IC22 CD4007; IC23
 * CD4069) runs from +15 V and ground. Each EG's input transistor (Q20 / Q22, see MS_VTRIG) is on at rest and off while
 * its input is triggered.
 * The switches. The CD4007's third pair (gate 10, P source 11, N source 9, common drain 12) and IC22's other two
 * N-channels are used as analog switches into the timing capacitors. Their on-resistance is not on the data sheet as
 * such; its static table gives, at 25 C, typical, the current at a small voltage across a channel with its gate at the
 * supply: 1 mA at 0.4 V (VDD 5), 2.6 mA at 0.5 V (10), 6.8 mA at 1.5 V (15), the same for both kinds (IOL, IOH; the
 * CD4069UB's table is the same). EG_RON: the voltage over the current at the row whose gate drive is nearest, linear in
 * conductance between rows: 400, 192, 221 ohms at 5, 10, 15 V (15 V's figure is taken at 1.5 V across, a little into the
 * curve's bend: Fig. 5 has its slope at the origin some 25 % steeper. A: the table's number). Where a switch's resistance
 * matters (its pot near 0) the voltage across it is volts and the channel leaves the linear region (Fig. 5: some
 * 27 mA at VGS 15 V): EG1's ATTACK at 0 then takes 0.15 ms longer to its middle; not modelled. A P-channel here has its
 * source below the supply (IC19 pin 11 at 10 V, IC22 pin 11 at 8.87 V) with its substrate on +15 V: the body effect
 * raises its threshold and its resistance some; the data sheet does not give it (A: not modelled).
 * The thresholds. A CD4007 / CD4069 inverter turns at half its supply, 7.5 V (A: the typical transfer curves are
 * centred there; the table bounds it to 2.5 .. 12.5 V). The diodes are 1S1555s (D1555_IS, D1555_NVT). */
#define EG_VTH 7.5f
static inline FM1_HOT float eg_ron(float vgs)
{
    return 1.f / (vgs < 10.f ? 2.5e-3f + (vgs - 5.f) * (2.6e-3f / 0.5f - 2.5e-3f) * 0.2f
                             : 2.6e-3f / 0.5f + (vgs - 10.f) * (6.8e-3f / 1.5f - 2.6e-3f / 0.5f) * 0.2f);
}
/* a 1S1555 across a node fed I0 through conductance G: its volts u, G u + Is (e^(u / nVT) - 1) = I0, which is a 1S1555
 * in series with 1 / G across I0 / G (ms_d1555t). eg_dlin(G) has what the block needs for it: 1 / G, that for the table,
 * and the diode as a conductance, Is / nVT, which it is while u is small: its curve departs from that line by
 * Is (e^t - 1 - t) ~ Is t^2 / 2 (t = u / nVT), under half a float's last bit (2^-25) of I0 while u is under
 * nVT 2^-24 (G + Is / nVT) / Is. Then u is I0 / (G + Is / nVT) to the last bit (a capacitor long empty, or a node held
 * near 0 V by a small resistance: DELAY or HOLD at 0) */
static inline FM1_HOT eg_dlin_t eg_dlin(float g)
{
    eg_dlin_t d;
    float gl = g + D1555_IS / D1555_NVT;
    d.ig = 1.f / g;
    d.il = 1.f / gl;
    d.ul = gl * (D1555_NVT * 5.9604645e-8f / D1555_IS);
    d.d = ms_d1555_r(d.ig);
    return d;
}
static inline FM1_HOT float eg_diode(const eg_dlin_t *dl, float i0)
{
    float ul = i0 * dl->il;
    if (i0 <= 0.f) return i0 * dl->ig;              /* (reverse: the diode carries nothing) */
    if (ul <= dl->ul) return ul;                    /* (small: the diode a conductance, eg_dlin) */
    return ms_d1555t(i0 * dl->ig, &dl->d);
}
/* EG1 (KLM-127, bottom right).
 *  - DELAY: Q20's collector (R155 2.2 k from +15 V) is node X; VR27 (DELAY, 2 M A) and D25 (anode on Y) both join X to
 *    node Y; R194 3.3 k from Y to C39 6.8 uF; R167 1 M from Y to IC19's first inverter (pins 6 -> 13 / 8), whose output
 *    goes through the second (3 -> 1 / 5); R166 10 M from that output back to pin 6: a Schmitt trigger, pin 6 = (10 Y +
 *    out) / 11, turning up at Y = 8.25 V and down at 6.75 V. At rest Q20 is on (X low: C39 is emptied through R194 and
 *    D25, and through VR27). Triggered, Q20 lets go: C39 charges through R155 + VR27 + R194, and Y stands above it by
 *    R194's share: (15 - C39) x 3.3 k / (5.5 k + VR27); at C39 = 0 that is 9.0 V with VR27 at 0, over 8.25 V, so DELAY
 *    at 0 is no delay. Y's last 11 M (R167 + R166, to the output, low until it turns) is in it. At 10 (2 M) the attack
 *    starts 12.1 s after the trigger. Q20 at rest: its base gets (15 - Vbe - D23) through R158 + R157 (D23 a 1S1555 at
 *    43.5 uA: 0.427 V), 43.5 uA, less R156's 0.65 V / 33 k: 23.8 uA; at hFE 365 (2SC1685S: 290 .. 460) that is 8.7 mA,
 *    over R155's 6.8 mA (saturated at any hFE once C39 is empty) but under R155's plus C39's 3.7 mA at most: emptying a
 *    full C39, Q20 comes out of saturation until C39's current is under 1.9 mA, some 15 ms (not modelled).
 *  - IC19's output is the gate of the third pair (pin 10): high, the N-channel (pin 9, VR28 ATTACK 2 M A to ground)
 *    takes C38 3.3 uF down to 0 V; low, the P-channel (pin 11, VR29 RELEASE 2 M A from R159 1 k / R160 2 k: 10 V behind
 *    667 ohms) takes it back to 10 V.
 *  - IC18a (TL082) follows C38: R164 / R165 2.7 k halve it to REV OUT (J11: +5 V .. 0, 1.35 k). IC18b (R163 20 k,
 *    R162 15 k) gives -0.75 of it, -7.5 V at rest, 0 V at the top, to the KLM-128: R1 1 k / R2 2 k to ground, to the VCOs'
 *    FREQ normal (-5 .. 0 V behind 667 ohms); R19 1 k / R18 2 k to +15 V, EG1 OUT (J12: 0 .. +5 V, 667 ohms); R20 10 k /
 *    R21 20 k to +15 V, the modulation VCA's CONTROL normal (0 .. +5 V behind 6.67 k). */
#define EG_R155 2.2e3f
#define EG_R194 3.3e3f
#define EG_C39 6.8e-6f
#define EG_R11M (10e6f + 1e6f)                      /* R166 + R167 (EG1), R188 + R190 (EG2's HOLD) */
#define EG_C38 3.3e-6f
#define EG_R1VCO (1e3f * 2e3f / 3e3f)               /* R1 / R2: FREQ's normal; R19 / R18 the same (MS_ROUT) */
#define EG_RMVCA (10e3f * 20e3f / 30e3f)            /* R20 / R21: CONTROL INPUT's normal */
/* EG2 (KLM-127, left).
 *  - Its input (Q22) and HOLD: Q22's collector (R185 10 k from +15 V), high while triggered, feeds IC23 (CD4069) pin 1;
 *    that inverter's output (pin 2) charges C42 10 uF through VR34 (HOLD TIME, 2 M A) and empties it at once through D30
 *    (VR34 bridged). C42 goes through R190 1 M to an inverter with R188 10 M back from the next one's output, a Schmitt
 *    trigger (8.25 V up, 6.75 V down, as IC19's); R189 100 k between them. With the input triggered, C42 is low: the
 *    gate is on; let go, C42 rises through VR34 and the gate ends when it reaches 8.25 V: 17.4 s at 10 (R188 + R190's
 *    11 M to the then-low output in it), from the bottom D30 left it at.
 *  - An edge pulse: C43 .022 uF from Q22's collector to R191 1 M (to ground) and D28 into R192 1 M and IC23 pin 13; its
 *    output (12) pulls the Schmitt's second input (R189's end) low through D29 while pin 13 is over 7.5 V: as Q22 lets
 *    go C43 throws pin 13 up to 14.7 V - D28 and it decays with C43 (R185 + R191 || R192), 11.2 ms; D28 drops 0.348 V at
 *    the 7.5 uA it carries there (pin 13 at 7.5 V through R192): 7.17 ms. All that time the gate is held off: at every
 *    new trigger EG2's gate opens 7.17 ms late (also when HOLD had kept it on: a gap, and so a new attack). After the
 *    trigger ends C43 empties through R191 (22 ms): a trigger soon after the last gets a shorter pulse.
 *  - The gate (the third inverter's output, high = on) is the gate of IC22's decay switch (pins 3 / 4 / 5) and, through
 *    C41 .0033 uF and D26, Q21's latch: R184 100 k from +15 V to Q21's collector, R200 47 k, R183 100 k into IC23 pin 11,
 *    whose output (10) drives IC22's third pair (pin 10) and R182 100 k back to Q21's base. The gate's rising edge throws
 *    pin 11 up through C41 (R200 x C41 = 0.16 ms, against the CMOS's tenths of a us): pin 10 goes low, R182 takes Q21's
 *    base down, Q21 lets go, R184 holds pin 11 up: the attack (pin 11 the P-channel, from R180 470 / R179 680, 8.87 V
 *    behind 278 ohms, through VR33 ATTACK 2 M A). Q21's base also has R181 43 k from IC21 (C40's follower) and R176
 *    150 k from -15 V: it comes on, ending the attack, at IC21 = 43 k (0.65 V (1 / 43 k + 1 / 150 k + 1 / 100 k) +
 *    15 V / 150 k) = 5.42 V (Vbe 0.65 V, A; its base current, 75 uA / hFE into 25 k, adds 5 mV: not counted). Then pin
 *    10 is high, R182 holds Q21 on whatever EG2 does, and C40 goes through the N-channel (pin 9), the decay switch
 *    (pins 5 -> 4), R178 1 k and VR32 (DECAY, 1 M A) to SUSTAIN's wiper. The gate low pulls pin 11 down through D26
 *    (ending an attack too) and turns on IC22's first N-channel (pins 6 / 7 / 8: gate from the Schmitt's output): C40
 *    goes to ground through VR30 (RELEASE, 1 M A; the scan prints "VR31 1MA" here and "VR31 10KB" at SUSTAIN: by the
 *    panel's order, HOLD VR34 .. RELEASE VR30, RELEASE is VR30).
 *  - SUSTAIN: VR31 10 k B with R168 2.7 k across it, under R169 from +15 V (the scan reads 43 k, which gives 0 .. 0.71 V;
 *    4.3 k gives the 0 .. 4.96 V the rest of the circuit asks for: A); its wiper also feeds IC20a's + input through
 *    R171 100 k / R172 100 k (200 k to ground): open 0 .. 4.93 V, behind up to 2.8 k, which the decay current also
 *    crosses. IC20a (R177 100 k from IC21, R173 100 k back) gives wiper - EG2: REV OUT through R170 1 k (J23); IC20b
 *    (R174 / R175 10 k, + on ground) inverts it, EG2 - wiper, TO VCF through R161 1 k: the filters' EG2 / EXT normals,
 *    both pots' tops in parallel while both jacks are empty. */
#define EG_C40 6.8e-6f
#define EG_VA (15.f * 680.f / 1150.f)               /* R180 470, R179 680: 8.87 V */
#define EG_RA (470.f * 680.f / 1150.f)              /* 278 ohms */
#define EG_TH2 (43e3f * (0.65f * (1.f / 43e3f + 1.f / 150e3f + 1.f / 100e3f) + 15.f / 150e3f))   /* R181, R176, R182: 5.42 V */
#define EG_C42 10e-6f
#define EG_C43 0.022e-6f
#define EG_R185 10e3f
#define EG_R191 1e6f
#define EG_R192 1e6f
#define EG_VD28 0.3479f                             /* D28 at 7.5 uA: nVT ln(1 + 7.5 uA / Is) */
#define EG_R161 1e3f
/* A sample of each of the EGs' parts (ms20_render, which also tries them at a block's start: a part that one sample with
 * its inputs as they were leaves as it was, bit for bit, is standing still, and is not worked out while they stay so).
 * EG1's DELAY (EG_R155): node Y over C39, read by IC19's Schmitt (pin 6 = (10 Y + its output) / 11). With Q20 off (g1),
 * R155 + VR27 from +15 V, R194 to C39 and the 11 M to the output; with Q20 on, X is down and VR27 and D25 take Y to it.
 * IC19's output high: the attack */
static inline FM1_HOT void eg1_delay(float *c39, uint8_t *e1g, uint32_t g1, float ga, float rp, const eg_dlin_t *dl)
{
    float vo = *e1g ? 15.f : 0.f, y;
    if (g1)
        y = (15.f * ga + *c39 * (1.f / EG_R194) + vo * (1.f / EG_R11M)) * rp;
    else
        y = eg_diode(dl, *c39 * (1.f / EG_R194) + vo * (1.f / EG_R11M));
    *c39 += (y - *c39) * (1.f / (EG_R194 * EG_C39 * MS_FS));
    *e1g = (uint8_t)(y > (*e1g ? 6.75f : 8.25f));
}
/* EG2's edge pulse (see EG_C40). Q22's collector, n1, is high while triggered (g2): C43 into R191 and D28 + R192 (D28
 * as at the 7.5 uA where pin 13 turns); returns the pulse, pin 13 over 7.5 V */
static inline FM1_HOT uint32_t eg2_edge(float *c43, uint32_t g2)
{
    float e, i43;
    if (g2) {
        e = (15.f - *c43 + EG_R185 * EG_VD28 / EG_R192) * (1.f / (1.f + EG_R185 / EG_R191 + EG_R185 / EG_R192));
        if (e <= EG_VD28) e = (15.f - *c43) * (1.f / (1.f + EG_R185 / EG_R191));
    } else
        e = -*c43;                                  /* Q22 on: its collector at ground */
    i43 = e * (1.f / EG_R191) + (e > EG_VD28 ? (e - EG_VD28) * (1.f / EG_R192) : 0.f);
    *c43 += i43 * (1.f / (EG_C43 * MS_FS));
    return g2 && e - EG_VD28 > EG_VTH;
}
/* EG1: C38 at +10 V at rest; IC19's output high lets it down to 0 V through ATTACK (ra), low back up through RELEASE
 * (rr). e1: 0 at rest, 1 at the top */
static inline FM1_HOT float eg1_step(float e1, uint32_t e1g, float ra, float rr)
{
    if (e1g) e1 += (1.f - e1) * ra;
    else e1 -= e1 * rr;
    return e1;
}
/* EG2 (C40): the attack toward 8.87 V while the latch (l) holds; then, the gate (g) on, to SUSTAIN's wiper; the gate off,
 * to ground. Returns the wiper as IC20a sees it: sus, moved by the decay current across sus_r (kw: its share). st: the
 * stage for the screen */
static inline FM1_HOT float eg2_step(float *e2, uint8_t *st, uint32_t l, uint32_t g, float sus, float kw, float ra, float rd, float rr)
{
    float vw = sus;
    if (l) { *e2 += (EG_VA - *e2) * ra; *st = 1; }
    else if (g) {
        vw = sus + (*e2 - sus) * kw;
        *e2 += (sus - *e2) * rd;
        *st = 2;
    } else {
        *e2 -= *e2 * rr;
        *st = 3;
        if (*e2 < 1e-6f) { *e2 = 0.f; *st = 0; }
    }
    return vw;
}

/* The keyboard: a ladder of 1 % resistors, a semitone a step, so its voltage is proportional to the frequency. 1 V at
 * the lowest C (C3 at 8'), 8 V at the highest (the specifications; the adjustment procedure halves it an octave down).
 * MIDI note 48 is that lowest C: 2^((note - 48) / 12) V, by whole notes (ms_kb_hi) times by 256ths of one (ms_kb_lo),
 * worked out by ms_exp2 once (ms20_init): a whole note's is ms_exp2's own, bit for bit; a frame's costs two loads */
static float ms_kb_hi[128], ms_kb_lo[256];
static FM1_HOT void ms20_init(ms20_t *s)
{
    uint32_t i;
    uint8_t *b = (uint8_t *)s;
    for (i = 0; i < sizeof *s; i++)
        b[i] = 0;
    s->rng = 0x2F6E2B1u;
    s->cv = 0.f;                                    /* C6, the keyboard's hold capacitor, discharged: no key yet */
    s->kt13 = s->kt17 = s->kt18 = KT_VSAT;          /* no key: IC13 high, C17 charged to it, IC18 high (TRIG OUT +5 V) */
    s->c42 = 15.f;                                  /* HOLD's capacitor charged, its Schmitt's output high: EG2's gate off */
    s->e2nb = 1;
    s->mg_up = 1;
    s->sync_hi = 1;
    s->fm_y = 1.f;
    s->hp_t = s->lp_t = 0.01f;
    s->hp_t2 = s->lp_t2 = 0.01f * (1.f / MS20_K35_R);
    s->hp.e = s->lp.e = s->vca_e = 1.f;             /* (x 0, w 0) */
    s->hp_f = s->lp_f = s->vca_vx = s->mvca_c = s->d22_a = s->d22_rg = -1e30f;   /* (none yet) */
    for (i = 0; i < 4u; i++) s->blk_k[i] = -1e30f;
    s->esp_ic1 = KT_VSAT;                           /* the ESP at rest: IC1b high (TRIG OUT +5 V) */
    for (i = 0; i <= 32u; i++) s->ga[i] = ms_exp2((float)i * MS_GLIDE_L2);   /* (ms20_glide) */
    for (i = 0; i < 128u; i++) ms_kb_hi[i] = ms_exp2(((float)(i * 256u) * (1.f / 256.f) - 48.f) * (1.f / 12.f));
    for (i = 0; i < 256u; i++) ms_kb_lo[i] = ms_exp2((float)i * (1.f / 256.f) * (1.f / 12.f));
}

/* ---- The modulation generator (KLM-127, page 3).
 *  - IC14 (TL081, pin 3 on ground: the "PW" box under its ground symbol names the ground's return, as "FG-1" does at J6)
 *    integrates into C22 0.1 uF. IC15a (1/2 4558, pin 2 on ground) is a Schmitt trigger: R149 20 k from IC14's output
 *    and R150 100 k from its own to pin 3, so it turns where IC14 is at -/+ R149 / R150 x 13.5 V: +-2.7 V, the
 *    triangle's peaks. IC15a high (+13.5 V): the integrator's input is positive and the triangle falls.
 *  - FREQUENCY: IC15a's output across R147 2.2 k, VR25 10 k B and R148 48 to ground; the wiper (lo = R148 + p VR25 under
 *    it, hi = R147 + (1 - p) VR25 over it) is a source of 13.5 lo / 12248 behind lo || hi, through R154 8.2 k to the
 *    node joining Q17's and Q18's channels. The other end of Q17's channel is one end of VR26 (WAVE FORM, 1 M B), of
 *    Q18's the other; VR26's wiper is IC14's pin 2. One FET conducts at a time: the current goes through the part of
 *    VR26 on its side (w 1 M for Q17, (1 - w) 1 M for Q18), the other part hangs from the wiper and carries nothing.
 *  - Q17 / Q18: 2SK30A. The schematic gives no rank; the parts list has 2SK-30(O) x 4 and 2SK-30(GR) x 4, and the others
 *    drawn are F1 (KLM-128), Q23, Q1, Q12 "K30A(GR)" and Q5, Q8 "K30A(O)": Q17 and Q18 are the last two O's. Q18's gate:
 *    R153 10 M from IC15a's output; Q17's: R151 10 M from IC15b's (IC15b, pin 5 on ground, inverts IC15a: it also
 *    drives R152 4.7 k and LED1 to -15 V, the panel's MG lamp, lit while IC15b is high: IC15a low, the triangle rising;
 *    at -13.5 V it leaves 1.5 V across R152 and LED1, under a LED's drop: dark. IC15a never sees that load). So Q18
 *    conducts while IC15a is high (the fall), Q17 while it is low (the rise); the other's gate is at -13.5 V, 2.5 V or
 *    more under its channel: off (VGS(off) is -0.95 V in the O rank). The conducting FET's gate, pulled up through 10 M,
 *    stands a junction's drop over the lower end of its channel, and (13.5 - MG_VGF - that end) / 10 M (1.3 uA) goes
 *    into the channel: in the fall it adds to the integrator's current, in the rise it takes from it. Its share is R154
 *    and the divider against VR26's part: at FREQUENCY 0 (53 mV from the divider) it is 20 % of the current, and the
 *    triangle rises for 60 % of the cycle at WAVE FORM 5 (0.092 Hz); at the ends of WAVE FORM the long half is 20 % slower
 *    or faster (0.077 .. 0.115 Hz). With the channel's resistance, WAVE FORM moves the rate 2.08 .. 2.12 Hz at
 *    FREQUENCY 1, 20.05 .. 20.10 Hz at 10 (without the FETs' parts the rate stands still).
 *  - The channel: Toshiba's 2SK30ATM sheet, IDSS 0.6 .. 1.4 mA in the O rank (A: the geometric middle, 0.917 mA), and
 *    its typical VGS(off) against IDSS (a straight line on log-log, 1.0 V at 1 mA, 0.5 V at 0.3 mA, 2.65 V at 6 mA):
 *    0.95 V. The square law with those (the sheet's ID - VDS curves at VGS 0, IDSS 2.75 mA, bear it out: 1.1 mA at
 *    0.4 V against 1.09), the gate MG_VGF over the source: ID = IDSS / Vp^2 (2 (Vp + Vgf) VDS - VDS^2), 340 ohms at
 *    the start, more as it carries (0.4 V at the 1.05 mA of FREQUENCY 10 with WAVE FORM at an end), saturating at
 *    2.1 mA (never reached). Solved for each half with the rest of the loop (ms20_mg_i). The TL081's offset (3 mV typ.,
 *    either sign) would tilt the slowest triangle some 6 %: not modelled (A: it is a unit's, not the circuit's).
 *  - The rectangle: IC15a's output through D14 (1S1555) and R145 4.3 k, R146 2.7 k to ground: J7. D14 conducts while
 *    IC15a is high: 13.5 V less D14's drop at the current it carries (1.84 mA open: 0.594 V, 4.98 V at J7 behind
 *    1.66 k; solved with whatever is patched, ms20_render); while IC15a is low D14 is off and J7 is R146 alone, 0 V
 *    behind 2.7 k.
 *  - The triangle: IC14's output through R144 1 k to J3 (MS_ROUT), whose tip is also TOTAL's normal (J4: R72 100 k to
 *    ground, R71 10 k into IC6, a follower): ms20_nets joins them while nothing is in J4. */
#define MG_C22 0.1e-6f
#define MG_TH (KT_VSAT * 20e3f / 100e3f)            /* R149, R150: the Schmitt's turns, +-2.7 V */
#define MG_R147 2.2e3f
#define MG_VR25 10e3f
#define MG_R148 48.f
#define MG_R154 8.2e3f
#define MG_VR26 1e6f
#define MG_RG 10e6f                                 /* R151 (Q17's gate), R153 (Q18's) */
#define MG_IDSS 0.9165e-3f                          /* 2SK30A, O rank: sqrt(0.6 x 1.4) mA (A: where in it) */
#define MG_VP 0.95f                                 /* its VGS(off), the sheet's typical line at that IDSS */
#define MG_VGF 0.5f                                 /* a gate junction forward at ~1.3 uA (A: no sheet gives it; +-0.1 V moves the gate's current 0.8 %) */
#define MG_R145 4.3e3f
#define MG_R146 2.7e3f
#define MG_K146 (MG_R146 / (MG_R145 + MG_R146))
#define MG_R144 1e3f
#define MG_R72 100e3f                               /* TOTAL's (J4) R72, on J3's tip through its normal */
/* the current into C22 in one half: vth the divider's volts (its size), rs R154 plus its resistance, ra VR26's part on
 * the conducting FET's side; up: Q17 (the rise, the gate's current against the divider's), else Q18. x the channel's
 * volts: the node's current law, I (1 + ra / rs + ra / RG) = vth / rs +- (13.5 - Vgf) / RG - x (1 / rs [+ 1 / RG
 * rising]), against the square law I = b x (2 Vo - x): concave and rising in x, so Newton from 0 climbs to it */
static FM1_HOT float ms20_mg_i(float vth, float rs, float ra, uint32_t up)
{
    const float b = MG_IDSS / (MG_VP * MG_VP), vo = MG_VP + MG_VGF, ig = (KT_VSAT - MG_VGF) / MG_RG;
    float d = 1.f + ra / rs + ra / MG_RG, k = vth / rs + (up ? -ig : ig), c = 1.f / rs + (up ? 1.f / MG_RG : 0.f), x = 0.f;
    uint32_t it;
    if (b * vo * vo * d - k + vo * c <= 0.f) return b * vo * vo;   /* (saturated: not with these parts) */
    for (it = 0; it < 6u; it++) x -= (b * x * (2.f * vo - x) * d - k + x * c) / (2.f * b * (vo - x) * d + c);
    return b * x * (2.f * vo - x);
}

/* ---- Patch panel network solver
 * Each output is a Thevenin source behind its output resistor; each plugged input sees its internal bias
 * voltage and impedance (normal broken). Connected jack groups resolve to sum(V / R) / sum(1 / R),
 * handling dummy plugs, the momentary switch, output loading, and arbitrary jack pairs uniformly.
 * Component values from the service manual (see docs/MS20-CIRCUIT.md). */
static FM1_HOTDATA const float MS_ROUT[MS_NSRC] = {             /* ohms */
    [SRC_KBD_CV] = 100.f,                           /* R46 */
    [SRC_KBD_TRIG] = 1660.f,                        /* (ms20_rout: with D11; R82 4.3 k, R81 2.7 k) */
    [SRC_MG_TRI] = 1000.f,                          /* R144 */
    [SRC_MG_RECT] = 1659.f,                         /* (ms20_rout: with D14; R145 4.3 k || R146 2.7 k, or R146 alone) */
    [SRC_EG1] = 667.f,                              /* R19 1 k, R18 2 k */
    [SRC_EG1_REV] = 1350.f,                         /* R164, R165 2.7 k */
    [SRC_EG2_REV] = 1000.f,                         /* R170 */
    [SRC_SH] = 1000.f,                              /* R7 */
    [SRC_MVCA] = 470.f,                             /* R23 */
    [SRC_WHITE] = 1000.f, [SRC_PINK] = 1000.f,      /* R37, R30 */
    [SRC_WHEEL] = 1.f,                              /* (ms20_rout: with the wheel's position) */
    [SRC_BUTTON] = 0.f,                             /* (a contact: see ms20_nets) */
    [SRC_SIGNAL] = 655.f,                           /* (ms20_rout: with VOLUME; R119 1 k, VOLUME 10 k B, the phones' 2.35 k) */
    [SRC_PHONES] = 220.f,                           /* R43, R46 */
    [SRC_ESP_AMP] = 2405.f,                         /* R47 22 k || R46 2.7 k */
    [SRC_ESP_BPF] = 2126.f,                         /* R39 10 k || R40 2.7 k */
    [SRC_ESP_FV] = 451.f,                           /* (ms20_rout: with CV ADJUST; R36 470, VR4 10 k A, R38 1 k) */
    [SRC_ESP_ENV] = 1350.f,                         /* R11, R35 2.7 k */
    [SRC_ESP_TRIG] = 1659.f,                        /* (ms20_rout: with D1; R9 4.3 k || R34 2.7 k, or R34 alone) */
    [SRC_VCO1] = 1000.f, [SRC_VCO2] = 1000.f,       /* (not on an MS-20: taken as 1 k) */
    [SRC_MIDI_CLK] = 1000.f,                        /* FM-1 virtual MIDI clock S-trigger output (2 PPQN) */
};
/* The output stage (KLM-127, KLM-128): IC11's output through C33 1 uF and R119 1 k to the top of VOLUME, 10 k B (the
 * parts list's 24 mm 10KB, with the power switch: every other pot there is another knob's). Its wiper is SIGNAL OUT
 * (J35) and the headphone amplifier's input: R42 and R47, 4.7 k each, into IC5's two inverting halves, a load of
 * 2.35 k to ground that is always there. At v (0 .. 1) of the track: 1 k + (1 - v) 10 k above the wiper, v 10 k and the
 * 2.35 k below it */
#define MS_PH_R (4.7e3f * 0.5f)
static inline FM1_HOT float ms20_vol_rs(float v) { return 1e3f + (1.f - v) * 10e3f; }
static inline FM1_HOT float ms20_vol_rp(float v) { float r = v * 10e3f; return r * MS_PH_R / (r + MS_PH_R); }
/* LINE OUT: a mixer's line input, taken as 10 k, normalled to SIGNAL OUT (a lead in SIGNAL OUT: ms20_nets joins them
 * when nothing is in LINE OUT), so it loads VOLUME's wiper as a lead would. Its channel's gain (the FM-1's, no part of
 * the MS-20): VOLUME at 10 gives 10 / 11 of IC11's output at the FM-1's output, as FLAT-20 has always played it */
/* The ESP's first amplifier (IC7, pins 1-3): SIGNAL LEVEL (VR7, 1 M B) has one end on the input (after R51 2.2 k), the
 * other on the output (through C16), and its wiper on the inverting input; R53 1 M and C17 100 p also from the output
 * to it. Turning it up moves resistance from the input's side to the feedback's: at k (0 .. 1) the input sees
 * R51 + (1 - k) 1 M to the virtual ground, the feedback is k 1 M || R53. Gain 0 at 0, 0.66 at 5, 2.2 at 8, 227 at 10. */
static inline FM1_HOT float ms20_esp_rin(float k) { return 2200.f + (1.f - k) * 1e6f; }
static inline FM1_HOT float ms20_esp_rf(float k) { return k * 1e6f / (k + 1.f); }
/* ---- The ESP's filters (KLM-129). IC7's output (pin 7) through R55 680 over R56 1 k to ground: 0.595 of it behind
 * R55 || R56, 405 ohms, into LOW CUT, a unity-gain Sallen-Key high-pass on IC6a (pins 1-3, a follower): C12 .033 and
 * C10 .033 in series to pin 3; from between them R52 2 k and a gang of VR6 to IC6a's output, from pin 3 R45 2 k and
 * another gang to ground. Then HIGH CUT, two unity-gain Sallen-Key low-passes: R44 2 k and a gang of VR5, a gang and
 * R42 2 k to IC6b's pin 5 (C9 .015 to ground), C8 .015 from between the gangs to IC6b's output (pin 7, on pin 6); the
 * same again on IC5a (R43, VR5, VR5, R41, C5 to pin 1, C7 to ground). IC5a's output is the band-passed signal (the
 * F-V converter's, through R33 10 k), and through R39 10 k over R40 2.7 k, J17 BAND PASS OUT.
 *  - Each section has equal resistors and equal capacitors (VR5 and VR6 are "100KCx4": four gangs of one pot): a
 *    Sallen-Key with those is critically damped, Q 1/2, two real poles at 1 / (2 pi R C), so HIGH CUT is four of
 *    them: 104 Hz .. 5.3 kHz (R 102 k .. 2 k), -3 dB at 0.435 of that. C5 reads "0.15" on the scan; it is taken as
 *    .015 (A): the other three capacitors of HIGH CUT are .015, the gangs make the sections alike, and the
 *    specification's "100 ~ 5,000 Hz" is the .015's range (0.15 would put the second section at 1.68 kHz with a Q of
 *    1.58, a 4.4 dB peak, at HIGH CUT 10).
 *  - LOW CUT is not quite: R55 || R56 is in series with C12, and the section is
 *    H = k s^2 C^2 R^2 / (s^2 C^2 R (R + Rs) + s C (2 R + Rs) + 1), k = R56 / (R55 + R56), Rs = R55 || R56:
 *    in band (C12, C10 shorted) the divider's 405 ohms work into R45's 2 k + gang, so it passes R / (R + Rs) of k:
 *    -1.6 dB at LOW CUT 10 (R 2 k), -0.03 dB at 0; its poles 2.20 kHz (Q 0.498) .. 47.2 Hz.
 *  - The pots, "C" (the reverse of an "A": ms_taper from the other end): each gang is used as a variable resistor, and
 *    turning the knob up raises the cut, so the part in circuit is 100 k ms_taper(1 - knob) (A: which end is in
 *    circuit, and the gangs alike). The sections are each driven by an op-amp's output and into a follower's input:
 *    none loads another. VR6's other two gangs are the F-V converter's smoothing (10 k + gang, C11 / C6 .056).
 *  - Realisation, trapezoidal and prewarped at each section's w0 (the bilinear transform of the circuit's response,
 *    exact at its corner). LOW CUT is solved node by node with trapezoidal companions for C12 and C10 (conductance
 *    g = C w0 / tan(w0 / 2 fs)), their volts and currents kept, because IC6a can clip: each edge of a clipped preamp's
 *    square is a 16 V step at the divider (2 x 8.04 V), and the high-pass passes it (LOW CUT 0: 0.996 of it; the
 *    worst input inside the rails gives 15 .. 18 V); its output then sits at the rail and pin 3 is solved without the
 *    follower. A HIGH CUT section is exactly (1 + s R C)^-2, whose bilinear transform is two prewarped trapezoidal
 *    one-poles (the same filter as its nodal solve, without the nodal solve's cancellation in single precision); it
 *    cannot clip (its impulse response is positive: nothing out of it exceeds what went in, and IC6a's output is
 *    within the rails). */
#define ESP_R55 680.f
#define ESP_R56 1e3f
#define ESP_KS (ESP_R56 / (ESP_R55 + ESP_R56))     /* 0.595 */
#define ESP_RS (ESP_R55 * ESP_R56 / (ESP_R55 + ESP_R56))   /* 405 ohms */
#define ESP_CL 0.033e-6f                            /* C12, C10 */
#define ESP_CH 0.015e-6f                            /* C8, C9; C5 (A, see above), C7 */
#define ESP_R2K 2e3f                                /* R52, R45; R44, R42; R43, R41 */
#define ESP_VR 100e3f                               /* VR6, VR5: 100 k C, four gangs each */
#define ESP_R37 10e3f                              /* the F-V low-pass (ms20_esp_fv) */
#define ESP_R54 10e3f
#define ESP_CF 0.056e-6f                            /* C11, C6 */
/* a section's companion conductance: C w0 / tan(w0 / 2 fs) */
static inline FM1_HOT float ms20_esp_g(float c, float w0) { return c * w0 / ms_tan(w0 * (0.5f / MS_FS)); }
/* the filters' constants for LOW CUT and HIGH CUT at lo, hi (0 .. 1): LOW CUT's resistance r (each side), its
 * capacitors' conductance g, ql, qs (ms20_esp_lc); HIGH CUT's r and its one-poles' k / (1 + k), k = tan(w0 / 2 fs);
 * the F-V low-pass's (ms20_esp_fv, on VR6's other gangs, so LOW CUT's knob) */
static FM1_HOT void ms20_esp_filters(ms20_espf_t *f, float lo, float hi)
{
    float r = ESP_R2K + ESP_VR * ms_taper(1.f - lo), g, a, e;
    g = ms20_esp_g(ESP_CL, 1.f / (ESP_CL * ms_exp2(0.5f * ms_log2(r * (r + ESP_RS)))));   /* w0 = 1 / (C sqrt(R (R + Rs))) */
    a = 1.f / (g * r);
    e = 1.f + g * ESP_RS;
    f->lg = g;
    f->lr = r;
    f->lql = 1.f / (e * (1.f + a) / r + g * (1.f + a));   /* the follower working */
    f->lqs = 1.f / (e * (2.f + a) / r + g * (1.f + a));   /* IC6a at a rail */
    f->le = e;
    f->lie = 1.f / e;
    f->lig = 1.f / g;
    f->lir = 1.f / r;
    f->ler = f->lir * f->le;                        /* ((1 + g Rs) / r: ms20_esp_lc's, here once) */
    r = ESP_R2K + ESP_VR * ms_taper(1.f - hi);
    g = ms_tan(0.5f / (MS_FS * r * ESP_CH));            /* w0 = 1 / (R C) */
    f->hr = r;
    f->hk = g / (1.f + g);
    {                                               /* the F-V low-pass: R37 + a gang + the CD4069's channel; a gang + R54 */
        float r1 = f->lr - ESP_R2K + ESP_R37 + eg_ron(15.f), r2 = f->lr - ESP_R2K + ESP_R54, w0, k, q;
        w0 = 1.f / (ESP_CF * ms_exp2(0.5f * ms_log2(r1 * r2)));
        k = ms_tan(w0 * (0.5f / MS_FS)) / (w0 * ESP_CF);   /* each capacitor: s + k i (prewarped at w0) */
        q = k / r1;
        f->fk = k;
        f->fir1 = 1.f / r1;
        f->fq = k * f->fir1;                        /* (ms20_esp_fv's q, here once) */
        f->fr2 = r2;
        f->fql = 1.f / ((r2 + k) * (1.f + q));          /* IC3 following */
        f->fqs = 1.f / ((r2 + k) * (1.f + q) + k);      /* IC3 at a rail */
    }
}
/* LOW CUT, a sample. st: C12's volts (A, R55 / R56's node, less B, between the capacitors) and current, C10's (B less
 * pin 3, P); vg k x IC7's output; g the capacitors' conductance, r R52 + its gang (= R45 + its gang); ql, qs: the
 * reciprocals of P's coefficient with the follower working and with IC6a at a rail (ms20_esp_filters). Node by node: at P,
 * C10's current is P / r, so B - P = u = P / (g r) + h2 / g; at A, (1 + g Rs) i1 = g (vg - B) - h1; at B, i1 = P / r +
 * (B - out) / r. Returns IC6a's output */
static inline FM1_HOT float ms20_esp_lc(float *st, float vg, const ms20_espf_t *f)
{
    const float g = f->lg, er = f->ler;            /* (1 + g Rs) / r */
    float h1 = g * st[0] + st[1], h2 = g * st[2] + st[3], b = h2 * f->lig, c = g * vg - h1 - h2;
    float p = (c - b * er) * f->lql, vo = p, u, i1;
    if (p > KT_VSAT || p < -KT_VSAT) {              /* IC6a at its rail: pin 3 no longer follows it */
        vo = p > 0.f ? KT_VSAT : -KT_VSAT;
        p = (c - (b - vo) * er) * f->lqs;
    }
    u = p * f->lir * f->lig + b;
    i1 = (g * (vg - p - u) - h1) * f->lie;
    st[0] = vg - ESP_RS * i1 - p - u;
    st[1] = i1;
    st[2] = u;
    st[3] = p * f->lir;
    return vo;
}
/* HIGH CUT, one section (IC6b; IC5a), a sample: (1 + s R C)^-2 as two trapezoidal one-poles (st: their states), vi
 * the section's input (an op-amp's output). Returns the follower's output */
static inline FM1_HOT float ms20_esp_hc(float *st, float vi, const ms20_espf_t *f)
{
    float v = (vi - st[0]) * f->hk, y = v + st[0];
    st[0] = y + v;
    v = (y - st[1]) * f->hk;
    y = v + st[1];
    st[1] = y + v;
    return y;
}
/* The F-V converter's low-pass (KLM-129): IC4's last inverter (CD4069, pin 12: 0 / 15 V behind its channel, eg_ron(15),
 * 221 ohms) through R37 10 k and a gang of VR6 to X, C11 .056 from X to IC3's output (a TL081 follower, pins 2, 6), a
 * gang and R54 10 k from X to pin 3, C6 .056 to ground: a unity-gain Sallen-Key with equal capacitors, exactly
 * 1 / ((1 + s R1 C) (1 + s R2 C)), R1 = 10 k + gang + 221, R2 = 10 k + gang: 25.8 Hz .. 284 Hz (278 Hz for R1) (LOW CUT 0 .. 10). VR1
 * (10 k B) and R22 4.7 k to -15 V on pins 1 and 5 are the TL081's offset null, trimmed out (A: to zero). IC3 stops at its
 * rail (13.5 V), below the pulses' 15 V when they join: then C11 is on 13.5 V, not on pin 3, solved without the
 * follower. Each capacitor as s + k i (trapezoidal, prewarped at 1 / (C sqrt(R1 R2))), st their s; at pin 3 (P)
 * i2 = (X - P) / R2, at X i1 = (vin - X) / R1 - i2 */
static inline FM1_HOT float ms20_esp_fv(float *st, float vin, const ms20_espf_t *f)
{
    const float k = f->fk, q = f->fq;
    float i2 = (st[0] + q * (vin - st[1])) * f->fql, p = st[1] + k * i2, vo = p, x, i1;
    if (p > KT_VSAT || p < -KT_VSAT) {              /* IC3 at its rail */
        vo = p > 0.f ? KT_VSAT : -KT_VSAT;
        i2 = (vo + st[0] + q * vin - st[1] * (1.f + q)) * f->fqs;
        p = st[1] + k * i2;
    }
    x = p + f->fr2 * i2;
    i1 = (vin - x) * f->fir1 - i2;
    st[0] = x - vo + k * i1;
    st[1] = p + k * i2;
    return vo;
}
/* The envelope follower (KLM-129): IC7's output through D4 (1S1555) and R48 1 k into C1 1 uF, R3 22 k across it; IC1a
 * (pins 1-3, R4 100 k / R2 100 k: x 2) reads it. C1 charges through D4 at the current it carries (ms_d1555t) and
 * R48, and lets go through R3 alone (22 ms). A sample: C1 as a trapezoidal companion (2 C fs, h) in parallel with R3
 * is vt = h rt behind rt = 1 / (2 C fs + 1 / R3); D4 and R48 + rt across a - vt (ms_d1555t; d4: ms_d1555_r of
 * R48 + rt, ESP_RD4). st: C1's volts and current. Returns C1's volts. A step of 10 V from rest: D4 at 9.4 mA, 0.67 V, at
 * first, 0.41 mA, 0.53 V, settled at 9.06 V; 63 % of that in 0.96 ms ((R48 || R3 + D4's dynamic resistance) C1, growing as the current falls). Let go, 22 ms. A 50 Hz
 * tone of 10 V: C1 tops up to 8.66 V at each peak and sags 4.36 V between (ENV OUT carries half of that ripple). The top: IC7 at 13.5 V
 * held, C1 at (13.5 - 0.54) x 22 / 23 = 12.4 V (D4 at 0.56 mA), IC1a at its rail from C1's 6.75 V: ENV OUT's top is
 * 6.75 V (the specification says 0 ~ +5 V) */
#define ESP_R48 1e3f
#define ESP_R3 22e3f
#define ESP_C1 1e-6f
#define ESP_RD4 (ESP_R48 + 1.f / (2.f * ESP_C1 * MS_FS + 1.f / ESP_R3))
static inline FM1_HOT float ms20_esp_env(float *st, float a, const ms_dr_t *d4)
{
    const float gc = 2.f * ESP_C1 * MS_FS, rt = 1.f / (gc + 1.f / ESP_R3), ir = 1.f / (ESP_R48 + rt);
    float h = gc * st[0] + st[1], vt = h * rt, d = a - vt, i = 0.f, v;
    if (d > 0.f)
        i = (d - ms_d1555t(d, d4)) * ir;            /* (D4's volts) */
    v = vt + rt * i;
    st[1] = gc * v - h;
    st[0] = v;
    return v;
}
/* ---- The ESP's outputs. AMP OUT (J9): IC7's output through R47 22 k over R46 2.7 k, 0.1093 behind 2.40 k. BAND PASS
 * OUT (J17): IC5a's through R39 10 k over R40 2.7 k, 0.2126 behind 2.13 k. ENV OUT (J29): IC1a's through R11 2.7 k over
 * R35 2.7 k, half, behind 1.35 k.
 * TRIG OUT (J30): IC1b (pins 5-7, 1/2 4558) compares the envelope (IC1a's output, on pin 6) with THRESHOLD: VR3 10 k
 * (the parts list's "Printed 10KB": linear) between R20 680 from +15 V and R1 820 to ground, its wiper through R21
 * 3.3 k to pin 5, and R19 100 k from pin 7 to pin 5. At w of the track the wiper is 15 (820 + w 10 k) / 11.5 k
 * (1.07 .. 14.11 V) behind (820 + w 10 k) || (680 + (1 - w) 10 k), so pin 5 is (vw R19 + vo rt) / (R19 + rt), rt
 * R21 + that: the turns move with the output, up at 1.56 V and back at 0.50 V with THRESHOLD at 0, 7.94 / 6.36 V at 5,
 * 14.09 / 13.07 V at 10 (past the envelope's 13.5 V: never). Pin 7 high (the envelope under the threshold) is TRIG OUT
 * high: 13.5 V through D1 (1S1555) and R9 4.3 k over R34 2.7 k, 4.98 V behind 1.66 k open (D1 at 1.84 mA, 0.594 V;
 * solved with whatever is patched, ms20_render); pin 7 low, D1 is off and TRIG OUT is R34 alone, 0 V behind 2.7 k. The
 * output slews (KT_SLEW). The TRIG lamp (the LED and R8 4.7 k from +15 V to pin 7) is lit while pin 7 is low; with pin
 * 7 high it has 1.5 V across it and R8, under the LED's knee: no current.
 * PEAK: TR5 (2SC1685) with its base on R5 100 k from IC1a's output and R6 150 k to -15 V, R7 2.7 k and the LED in its
 * collector: the base is 0.6 env - 6 V (60 k), and TR5 conducts from Vbe 0.65 V (KT_VBE), 11.08 V of envelope. */
#define ESP_R9 4.3e3f
#define ESP_R34 2.7e3f
#define ESP_K34 (ESP_R34 / (ESP_R9 + ESP_R34))
#define ESP_R19 100e3f
#define ESP_PEAK ((KT_VBE + 15.f * 100e3f / 250e3f) * 250e3f / 150e3f)   /* R5, R6: 11.08 V */
/* THRESHOLD at w (0 .. 1): IC1b's pin 5 is *vw + *kw x pin 7 */
static FM1_HOT void ms20_esp_thr(float w, float *vw, float *kw)
{
    float lo = 820.f + w * 10e3f, hi = 11500.f - lo, rt = 3.3e3f + lo * hi * (1.f / 11500.f);   /* R1 + VR3's lower part; R20 + its upper */
    *vw = 15.f * lo * (1.f / 11500.f) * ESP_R19 / (ESP_R19 + rt);
    *kw = rt / (ESP_R19 + rt);
}
#define MS_LINE_R 10e3f
#define MS_LINE_RL10 (1.f / (1.f / 10e3f + 1.f / MS_PH_R + 1.f / MS_LINE_R))   /* below the wiper at 10, with the lead */
#define MS_LINE_GAIN ((10.f / 11.f) * (1e3f + MS_LINE_RL10) / MS_LINE_RL10)
static FM1_HOTDATA const float MS_TERM[MS_NDST][2] = {          /* volts, ohms */
    [DST_TOTAL] = {0.f, 100e3f},                    /* R72 */
    [DST_FREQ] = {0.f, 100e3f},                     /* EG1 / EXT, 100 k A (ms20_rterm: with its knob) */
    [DST_VCO_CV] = {0.27f, 393e3f},                 /* the SCALE ladder (~400 k) to IC3's virtual ground; R207 22 M to +15 V */
    [DST_VCO2_CV] = {0.27f, 393e3f},                /* (VCO 2's ladder, the same; R205 / R206) */
    [DST_EXT_IN] = {0.f, 50e3f},                    /* R90 100 k, R75 100 k to IC8's virtual ground */
    [DST_HP_CUT] = {0.f, 100e3f}, [DST_LP_CUT] = {0.f, 100e3f},   /* EG2 / EXT, 100 k A (ms20_rterm: with its knob) */
    [DST_GAIN] = {0.f, 0.f},                        /* none: J22's tip goes only to D22's anode (R122 is behind it, on node B); D22 is solved in ms20_render */
    [DST_TRIG] = {15.f, 220e3f},                    /* R193, up (ms20_rterm: with R158 too, EG1 TRIG IN empty) */
    [DST_EG1_TRIG] = {15.f, 220e3f},                /* R158, up */
    [DST_SH_IN] = {0.f, 100e3f},                    /* R10 */
    [DST_SH_CLOCK] = {4.69f, 68.75e3f},             /* R38 220 k up, R13 100 k down */
    [DST_MVCA_IN] = {0.f, 100e3f},                  /* R17 to IC3's virtual ground */
    [DST_MVCA_CTL] = {0.f, 110e3f},                 /* R22 10 k, R25 100 k */
    [DST_ESP_IN] = {0.f, 1.0022e6f},                /* R51 2.2 k and SIGNAL LEVEL at 0 (ms20_rterm: with its knob) */
    [DST_LINE_OUT] = {0.f, MS_LINE_R},              /* (not on an MS-20: a mixer's line input) */
    [DST_SYNC_OUT] = {5.f, 100e3f},                 /* FM-1 audio sync trigger input: 100 k pull-up to +5 V */
};

static inline FM1_HOT float ms20_knob01(const ms20_patch_t *pt, uint32_t k) { return (float)ms20_knob(pt, k) * (1.f / (float)MS_KNOB_MAX); }
/* An output's resistance where a knob, the wheel or a diode sets it (MS_ROUT has the rest). SIGNAL OUT: see MS_PH_R.
 * KBD TRIG OUT: d11, IC18 high, D11 conducting (R82 || R81, 1.66 k), or not (D11 off: R81 2.7 k alone; see KT_VSAT).
 * MG OUT (rectangle): d14, IC15a high, D14 conducting (R145 || R146, 1.66 k), or not (R146 2.7 k alone; see MG_C22).
 * ESP TRIG OUT: d1, IC1b high, D1 conducting (R9 || R34, 1.66 k), or not (R34 2.7 k alone; see ESP_R9).
 * F-V CV OUT: R36 470 from IC3 to CV ADJUST's top, VR4 10 k A, R38 1 k under it; the wiper sees both sides: 451 ohms
 * at 10, 913 at 0, 2.9 k between. WHEEL: a 10 k B pot from +15 V to -15 V with its middle tap on ground (the
 * KLM-128's CONTROL WHEEL); the wiper is on one half, u = |V| / 15 of the way from the tap: 5 k u (1 - u), so 0 at
 * rest (the tap itself: taken as a contact, 1 ohm, as the momentary switch is) and 1.11 k at +-5 V */
static FM1_HOT float ms20_rout(uint32_t i, const ms20_patch_t *pt, float wheel_v, uint32_t d11, uint32_t d14, uint32_t d1)
{
    if (i == SRC_ESP_TRIG)                          /* J30: R9 || R34 through D1, or R34 alone with D1 off */
        return d1 ? ESP_R9 * ESP_K34 : ESP_R34;
    if (i == SRC_MG_RECT)                           /* J7: R145 || R146 through D14, or R146 alone with D14 off */
        return d14 ? MG_R145 * MG_K146 : MG_R146;
    if (i == SRC_KBD_TRIG)                          /* TRIG OUT: R82 4.3 k || R81 2.7 k through D11, or R81 alone with D11 off */
        return d11 ? KT_R82 * KT_R81 / (KT_R82 + KT_R81) : KT_R81;
    if (i == SRC_ESP_FV) {
        float x = 10e3f * ms_taper(ms20_knob01(pt, P_ESP_CV));
        return (470.f + 10e3f - x) * (1e3f + x) * (1.f / 11470.f);
    }
    if (i == SRC_WHEEL) {
        float u = (wheel_v < 0.f ? -wheel_v : wheel_v) * (1.f / 15.f), r = 5e3f * u * (1.f - u);
        return r > 1.f ? r : 1.f;
    }
    if (i == SRC_SIGNAL) {                          /* VOLUME's wiper: what is above it || what is below (0 at 0: 1 ohm) */
        float v = ms20_knob01(pt, P_VOLUME), a = ms20_vol_rs(v), b = ms20_vol_rp(v), r = a * b / (a + b);
        return r > 1.f ? r : 1.f;
    }
    return MS_ROUT[i];
}
/* An input's resistance to its bias where a knob sets it (MS_TERM has the rest). ESP SIGNAL IN: ms20_esp_rin. FREQ
 * and the filters' CUTOFF FREQ inputs: the jack is the top of a 100 k A pot (EG1 / EXT, EG2 / EXT) whose wiper is
 * loaded as ms_amount has it (100 k; 108.1 k): at a of the track, 100 k ((1 - a) + a L / (a + L)), 100 k at 0 down to
 * 50 k (FREQ) or 52 k (the filters) at 10 */
static FM1_HOT float ms20_rterm(uint32_t d, const ms20_patch_t *pt)
{
    float a, l;
    if (d == DST_TRIG) {                            /* EG1 TRIG IN's switch hangs EG1's input (R158 220 k up) on TRIG IN's tip */
        uint32_t i, j = MS_JACK_IN(DST_EG1_TRIG);
        for (i = 0; i < MS_NCABLE; i++)
            if (pt->cable[i][0] == j || pt->cable[i][1] == j)
                return MS_TERM[d][1];               /* a plug in EG1 TRIG IN: R193 alone */
        return MS_TERM[d][1] * 0.5f;                /* R193 || R158: 110 k */
    }
    if (d == DST_ESP_IN) return ms20_esp_rin(ms20_knob01(pt, P_ESP_LEVEL));
    if (d == DST_FREQ) a = ms_taper(ms20_knob01(pt, P_FM_EG)), l = 1.f;
    else if (d == DST_HP_CUT) a = ms_taper(ms20_knob01(pt, P_HP_EG)), l = 1.081f;
    else if (d == DST_LP_CUT) a = ms_taper(ms20_knob01(pt, P_LP_EG)), l = 1.081f;
    else return MS_TERM[d][1];
    return 100e3f * ((1.f - a) + a * l / (a + l));
}

static FM1_HOTDATA const uint8_t MS_DSRC[3] = {SRC_KBD_TRIG, SRC_MG_RECT, SRC_ESP_TRIG};   /* the diode outputs: D11, D14, D1 */
static FM1_HOTDATA const float MS_DRK[3][2] = {{KT_R82, KT_K81}, {MG_R145, MG_K146}, {ESP_R9, ESP_K34}};   /* (ms20_dout's rd, k) */
/* the sets with every diode off (D11, D14, D1: ms20_nsw_t), and in sw what it takes to sum a set again (ms20_nets_row) */
static FM1_HOT __attribute__((noinline)) void ms20_nets(ms20_nets_t *nt, ms20_nsw_t *sw, const ms20_patch_t *pt, uint32_t btn, float wheel_v)
{
    uint8_t root[MS_NJACK], used[MS_NJACK], id[MS_NJACK];
    uint32_t i, j;
    for (i = 0; i < MS_NJACK; i++) { root[i] = (uint8_t)i; used[i] = 0; id[i] = 255; sw->jnet[i] = 255; }
    for (i = 0; i < MS_NDST; i++) nt->plug[i] = 0;
    for (i = 0; i < MS_NSRC; i++) nt->onet[i] = 255;
    nt->nnet = 0;
    for (i = 0; i < MS_NCABLE; i++) {               /* union the cables' ends */
        uint32_t a = pt->cable[i][0], b = pt->cable[i][1];
        if (a >= MS_NJACK || b >= MS_NJACK) continue;
        if (a) used[a] = 1;
        if (b) used[b] = 1;
        if (a && b) {
            while (root[a] != a) a = root[a];
            while (root[b] != b) b = root[b];
            if (a != b) root[b] = (uint8_t)a;
        }
    }
    {                                               /* LINE OUT's normal: nothing in it, the mixer's lead is in SIGNAL OUT */
        uint32_t a = MS_JACK_OUT(SRC_SIGNAL), b = MS_JACK_IN(DST_LINE_OUT);
        if (!used[b]) {
            used[a] = used[b] = 1;
            while (root[a] != a) a = root[a];
            root[b] = (uint8_t)a;
        }
    }
    {                                               /* TOTAL's normal (J4): nothing in it, its tip is J3's (R72 on the MG's triangle) */
        uint32_t a = MS_JACK_OUT(SRC_MG_TRI), b = MS_JACK_IN(DST_TOTAL);
        if (!used[b]) {
            used[a] = used[b] = 1;
            while (root[a] != a) a = root[a];
            root[b] = (uint8_t)a;
        }
    }
    for (i = 1; i < MS_NJACK; i++) {                /* each set: its conductances and the voltages behind them */
        uint32_t r = i, k;
        float g;
        if (!used[i]) continue;
        while (root[r] != r) r = root[r];
        if (id[r] == 255) {
            if (nt->nnet >= MS_NCABLE * 2 + 1u) continue;
            id[r] = nt->nnet++;
            nt->nout[id[r]] = 0;
            nt->c[id[r]] = 0.f;
            nt->w[id[r]][0] = 0.f;                  /* (w[k][0] holds the set's total conductance until the end) */
        }
        k = id[r];
        if (i < MS_NSRC) {                          /* an output */
            if (i == SRC_BUTTON) {                  /* the momentary switch: a contact to ground, or nothing */
                sw->jnet[i] = (uint8_t)k;
                if (btn) nt->w[k][0] += 1.f;           /* (1 ohm to 0 V: c gains nothing) */
            } else if (nt->nout[k] < MS_NCABLE * 2 - 1u) {
                nt->onet[i] = (uint8_t)k;
                g = 1.f / ms20_rout(i, pt, wheel_v, 0u, 0u, 0u);
                sw->jnet[i] = (uint8_t)k;
                sw->g[i] = g;
                nt->out[k][1u + nt->nout[k]] = (uint8_t)i;
                nt->w[k][1u + nt->nout[k]] = g;
                nt->nout[k]++;
                nt->w[k][0] += g;
            }
        } else {                                    /* an input: its pull-up or pull-down */
            uint32_t d = i - (MS_NSRC - 1u);
            g = ms20_rterm(d, pt);
            g = g > 0.f ? 1.f / g : 0.f;            /* (0 ohms in MS_TERM: no termination) */
            sw->jnet[i] = (uint8_t)k;
            sw->g[i] = g;
            nt->c[k] += MS_TERM[d][0] * g;
            nt->w[k][0] += g;
            nt->plug[d] = 1;
            nt->net[d] = (uint8_t)k;
        }
    }
    nt->npl = 0;
    for (i = 1; i < MS_NDST; i++) if (nt->plug[i]) nt->pl[nt->npl++] = (uint8_t)i;
    for (i = 0; i < 3u; i++)                        /* the diode outputs in a set, their diode on */
        if (nt->onet[MS_DSRC[i]] != 255u) sw->gd[i] = 1.f / ms20_rout(MS_DSRC[i], pt, wheel_v, 1u, 1u, 1u);
    for (i = 0; i < nt->nnet; i++) {                /* divide through by the set's conductance */
        float gs = nt->w[i][0], inv = gs > 0.f ? 1.f / gs : 0.f;
        sw->cr[i] = nt->c[i];
        nt->c[i] *= inv;
        for (j = 1; j <= nt->nout[i]; j++) nt->w[i][j] *= inv;
    }
    {                                               /* the sets with one output first, numbered again (n1) */
        uint8_t perm[MS_NCABLE * 2 + 1], nid[MS_NCABLE * 2 + 1];
        uint32_t p = 0, q;
        for (i = 0; i < nt->nnet; i++) perm[i] = (uint8_t)i;
        for (i = 0; i < nt->nnet; i++) {
            if (nt->nout[i] != 1u) continue;
            if (i != p) {                           /* (swap sets i and p) */
                uint8_t b;
                float f;
                for (q = 0; q < MS_NCABLE * 2; q++) {
                    f = nt->w[i][q]; nt->w[i][q] = nt->w[p][q]; nt->w[p][q] = f;
                    b = nt->out[i][q]; nt->out[i][q] = nt->out[p][q]; nt->out[p][q] = b;
                }
                f = nt->c[i]; nt->c[i] = nt->c[p]; nt->c[p] = f;
                f = sw->cr[i]; sw->cr[i] = sw->cr[p]; sw->cr[p] = f;
                b = nt->nout[i]; nt->nout[i] = nt->nout[p]; nt->nout[p] = b;
                b = perm[i]; perm[i] = perm[p]; perm[p] = b;
            }
            p++;
        }
        nt->n1 = (uint8_t)p;
        for (i = 0; i < nt->nnet; i++) nid[perm[i]] = (uint8_t)i;
        for (i = 0; i < MS_NJACK; i++) if (sw->jnet[i] != 255u) sw->jnet[i] = nid[sw->jnet[i]];
        for (i = 0; i < MS_NSRC; i++) if (nt->onet[i] != 255u) nt->onet[i] = nid[nt->onet[i]];
        for (i = 1; i < MS_NDST; i++) if (nt->plug[i]) nt->net[i] = nid[nt->net[i]];
        for (i = 0; i < nt->n1; i++) { nt->w1[i] = nt->w[i][1]; nt->o1[i] = nt->out[i][1]; }
    }
}
/* set k (its jacks in order: js, nj) with the diodes in state d (bits 1 D11, 2 D14, 4 D1) and the switch closed or not
 * (btn): its constant part *c and its w[], summed as ms20_nets sums them (the jacks in order: the same numbers, the same
 * result) */
#define MS_NJSET (2u * MS_NCABLE + 4u)              /* the jacks a set can have: two a cable, four for the two normals */
static FM1_HOT void ms20_nets_row(const ms20_nets_t *nt, const ms20_nsw_t *sw, uint32_t k, const uint8_t *js, uint32_t nj,
                                  uint32_t btn, uint32_t d, float *c, float *w)
{
    uint32_t i, j, n, q = 1;
    float gs = 0.f, inv, g;
    for (j = 0; j < nj; j++) {
        i = js[j];
        if (i == SRC_BUTTON) { if (btn) gs += 1.f; continue; }
        g = sw->g[i];
        for (n = 0; n < 3u; n++) if (i == MS_DSRC[n] && (d >> n & 1u)) g = sw->gd[n];
        if (i < MS_NSRC) w[q++] = g;
        gs += g;
    }
    inv = gs > 0.f ? 1.f / gs : 0.f;
    *c = sw->cr[k] * inv;
    w[0] = gs;
    for (q = 1; q <= nt->nout[k]; q++) w[q] *= inv;
}
/* the diodes' and the switch's state d into the sets the render uses: their sets' rows for it (a copy, whatever the
 * patch), and the diodes' solves (ms20_dout) no longer good: the set's shares are another's */
static FM1_HOT void ms20_nets_sel(ms20_t *s, uint32_t d)
{
    ms20_nets_t *nt = &s->nets;
    ms20_nsw_t *sw = &s->nsw;
    uint32_t j, q;
    d &= sw->mask;                                  /* (a diode or the switch whose jack is empty is in no set: its state is
                                                       no matter) */
    if (d == sw->cur) return;
    sw->cur = (uint8_t)d;
    sw->dok &= (uint8_t)~(sw->mask & 7u);
    for (j = 0; j < sw->nrow; j++) {
        uint32_t m = sw->row[j];
        nt->c[m] = sw->c[d][j];
        for (q = 0; q <= nt->nout[m]; q++) nt->w[m][q] = sw->w[d][j][q];
        if (m < nt->n1) nt->w1[m] = nt->w[m][1];
    }
    for (j = 0; j < 3u; j++) {
        if (sw->mask >> j & 1u) {
            sw->cur_dw[j] = sw->dw[d][j];
            sw->cur_dr[j] = &sw->dr[d][j];
            sw->cur_r_rd[j] = sw->dr[d][j].r * (1.f / MS_DRK[j][0]);
        }
    }
}
/* the sets for the patch: made again when what they depend on is not what they were made from (a cable; a knob that
 * sets a jack's resistance, ms20_rout and ms20_rterm; the wheel, in a set), each patched diode output's and the
 * switch's sets with them, for every state; then the state d (bit 8: the switch closed). Returns whether they were made
 * again */
static FM1_HOT __attribute__((noinline)) uint32_t ms20_nets_mk(ms20_t *s, const ms20_patch_t *pt, float wheel_v, uint32_t d)
{
    static FM1_HOTDATA const uint8_t K[6] = {P_ESP_CV, P_VOLUME, P_ESP_LEVEL, P_FM_EG, P_HP_EG, P_LP_EG};
    ms20_nets_t *nt = &s->nets;
    ms20_nsw_t *sw = &s->nsw;
    union { float f; uint32_t u; } wb;
    uint32_t i, j, q, same = sw->ok, nj[4];
    uint8_t js[4][MS_NJSET];
    wb.f = wheel_v;
    for (i = 0; i < MS_NCABLE && same; i++) same = sw->cable[i][0] == pt->cable[i][0] && sw->cable[i][1] == pt->cable[i][1];
    for (i = 0; i < 6u && same; i++) same = sw->kp[i] == pt->p[K[i]] && sw->kf[i] == pt->f[K[i]];
    if (same && sw->jnet[SRC_WHEEL] != 255u) same = sw->wheel == wb.u;
    if (!same) {
        ms20_nets(nt, sw, pt, 0u, wheel_v);        /* (the switch open: its state is a row, as a diode's) */
        for (i = 0; i < MS_NCABLE; i++) { sw->cable[i][0] = pt->cable[i][0]; sw->cable[i][1] = pt->cable[i][1]; }
        for (i = 0; i < 6u; i++) { sw->kp[i] = pt->p[K[i]]; sw->kf[i] = pt->f[K[i]]; }
        sw->wheel = wb.u;
        sw->mask = sw->nrow = 0;
        for (i = 0; i < 3u; i++) {                  /* the patched diode outputs, their sets, where they are in them */
            uint32_t m = nt->onet[MS_DSRC[i]];
            sw->dr0[i] = ms_d1555_r(MS_DRK[i][0] / (1.f - MS_DRK[i][1]));   /* (an empty jack: w 1) */
            sw->dnet[i] = (uint8_t)m;
            if (m == 255u) continue;
            sw->mask |= (uint8_t)(1u << i);
            for (j = 0; j < sw->nrow && sw->row[j] != m; j++) ;
            if (j == sw->nrow) sw->row[sw->nrow++] = (uint8_t)m;
            sw->drow[i] = (uint8_t)j;
            for (q = 1; nt->out[m][q] != MS_DSRC[i]; q++) ;
            sw->dq[i] = (uint8_t)q;
        }
        sw->rd = 0;                                 /* (the sets something reads: an input in them; the wiper's, C33's sum) */
        for (i = 0; i < 3u; i++) {
            uint32_t m = sw->dnet[i], r;
            if (m == 255u) continue;
            r = m == nt->onet[SRC_SIGNAL];
            for (j = 1; j < MS_NDST; j++) r |= nt->plug[j] && nt->net[j] == m;
            sw->rd |= (uint8_t)(r << i);
        }
        if (sw->jnet[SRC_BUTTON] != 255u) {         /* the switch's set: a row of its own, or a diode's */
            uint32_t m = sw->jnet[SRC_BUTTON];
            sw->mask |= 8u;
            for (j = 0; j < sw->nrow && sw->row[j] != m; j++) ;
            if (j == sw->nrow) sw->row[sw->nrow++] = (uint8_t)m;
        }
        for (j = 0; j < sw->nrow; j++) nj[j] = 0;  /* the rows' jacks, in order (looked for once, not in every state) */
        for (i = 1; i < MS_NJACK; i++)
            for (j = 0; j < sw->nrow; j++)
                if (sw->jnet[i] == sw->row[j] && nj[j] < MS_NJSET) js[j][nj[j]++] = (uint8_t)i;
        for (i = 0; i < 16u; i++) {                 /* each state of them: their sets' rows, each one's share */
            if (i & ~(uint32_t)sw->mask) continue;
            for (j = 0; j < sw->nrow; j++)
                ms20_nets_row(nt, sw, sw->row[j], js[j], nj[j], i >> 3 & 1u, i, &sw->c[i][j], sw->w[i][j]);
            for (j = 0; j < 3u; j++)
                if (sw->mask >> j & 1u) {
                    sw->dw[i][j] = sw->w[i][sw->drow[j]][sw->dq[j]];
                    sw->dr[i][j] = ms_d1555_r(MS_DRK[j][0] / (1.f - sw->dw[i][j] * MS_DRK[j][1]));   /* (as ms20_dsolve has r) */
                }
        }
        sw->ok = 1;
        sw->cur = 255;                              /* (nt has every diode off and the switch open: ms20_nets_sel puts the
                                                       state's rows in) */
        sw->dok = 0;
    }
    ms20_nets_sel(s, d);
    return !same;
}

/* an input's voltage: what its cable's jacks settle at, or `normal` (what the jack's switch connects) with no plug in it */
#define MS_IN(d, normal) (nets->plug[d] ? s->nv[nets->net[d]] : (normal))
/* a trigger input: on while its voltage is under MS_VTRIG, 2.594 V (D31, D27, R187 100 k / R186 33 k into Q22's base) */
#define MS_TRIG(d, normal) (nets->plug[d] ? MS_JV(d) < MS_VTRIG : (normal))
/* (a trigger is read before the sets settle: their volts last sample; at a render's first, as the last one ended) */
#define MS_JV(d) (i ? s->nv[nets->net[d]] : s->jv[d])

/* What a VCO does with no control voltage. R203 220 k / R201 1 k off +15 V into R202 10 M (VCO 2: R205, R204, R206)
 * put 6.79 nA into the integrator whatever the keyboard says. The adjustment procedure (7-2) trims each VCO at 8' with
 * two screws: the high one sets the gain (VR1, VR6: the exponential pair's bias), the low one is the TL081's offset null
 * (VR2, VR5), which puts the summing node at d = 6.79 nA / (1 / R8' + 1 / 10 M): the trickle cancels at 8' exactly. At
 * the other footages it does not: in volts on the CV, R x 6.79 nA - d (1 + R / 10 M), R the SCALE resistance
 * (800 k / 2^n; n8: the position that is 8'). VCO 1 at 32': +4.0 mV, its lowest C 7 cents sharp (the procedure allows
 * 10 off 8'); with no key yet (0 V) it creeps at 0.13 Hz there and stands at 8'. */
static inline FM1_HOT float ms20_voff(uint32_t n, uint32_t n8)
{
    const float i0 = 15.f * 1e3f / 221e3f / 10e6f, r = 800e3f / (float)(1u << n), r8 = 800e3f / (float)(1u << n8);
    const float d = i0 / (1.f / r8 + 1e-7f);
    return r * i0 - d * (1.f + r * 1e-7f);
}

/* A diode output (KBD TRIG OUT: IC18, D11, R82, R81; MG OUT's rectangle: IC15a, D14, R145, R146; ESP TRIG OUT: IC1b,
 * D1, R9, R34; n its place in MS_DSRC): an op-amp's vo through
 * a 1S1555 and rd, over rg to ground (k = rg / (rd + rg)), the jack on their node, solved with the set it is in (its
 * voltage j0 without the jack, the jack's share w of its conductance): J = j0 + w k (vo - x), so the diode carries
 * (vo - x - J) / rd = (A - x) / r, r = rd / (1 - w k), A = vo - j0 / (1 - w k). Sets the output's volts and the set's.
 * The answer depends on vo and j0 alone while the sets stay as they are (w, r): with the same two (bit for bit) it is
 * the last one, not solved again. That check is inline where it is made (ms20_dout: a patched jack, every sample; a
 * call costs more than it), the solve (ms20_dsolve) not. An empty jack is j0 0, w 1, and no set reads it; nor does
 * anything read a set with no input in it that is not the wiper's (an output patched to the jack, nothing else): the
 * volts of those are only looked at (the scope, the caller after the render), so they are worked out then
 * (ms20_dlazy); with the op-amp at its rail (KT_VSAT; the MG's IC15a always) the diode is solved once, not every time
 * (ms20_nsw_t) */
static inline FM1_HOT __attribute__((always_inline)) void ms20_dout(ms20_t *s, float *nv, uint32_t n, float vo, float k)
{
    ms20_nsw_t *sw = &s->nsw;
    uint32_t m = sw->dnet[n], src = MS_DSRC[n];
    float j0 = nv[m];
    union { float f; uint32_t u; } bv, bj;
    bv.f = vo;
    bj.f = j0;
    if (!(sw->dok >> n & 1u) || bv.u != sw->dvo[n] || bj.u != sw->dj0[n]) {
        const ms_dr_t *d = sw->cur_dr[n];
        float a = vo - j0 * sw->cur_r_rd[n];
        float x = a > 0.f ? ms_d1555t(a, d) : a;
        sw->dsv[n] = (vo - x) * k;
        sw->dvo[n] = bv.u;
        sw->dj0[n] = bj.u;
        sw->dok |= (uint8_t)(1u << n);
    }
    s->sv[src] = sw->dsv[n];
    nv[m] += sw->cur_dw[n] * sw->dsv[n];
}
/* the diode outputs not solved with the sets every sample (lz: their jack empty, or their set read by nothing), their
 * volts as the sets saw them at the sample's solve, for whoever looks: d the diodes on then, vo1 IC1b's output then (the
 * ESP comes after, and may have turned D1 since: the sets' state then is st). Each as ms20_dout has it, in its order (a
 * diode's share in its set as the next one there sees it); no set's volts changed (nothing reads them) */
static FM1_HOT void ms20_dlazy(ms20_t *s, uint32_t d, float vo1, uint32_t lz)
{
    ms20_nsw_t *sw = &s->nsw;
    uint32_t n, q, st = (sw->cur & ~4u) | (d & 4u & sw->mask);
    float add[3] = {0.f, 0.f, 0.f};
    for (n = 0; n < 3u; n++) {
        const ms_dr_t *dr = &sw->dr0[n];
        float vo = n == 0u ? s->kt18 : n == 1u ? KT_VSAT : vo1, j0 = 0.f, a, x;
        if (!(lz >> n & 1u)) continue;
        if (!(d >> n & 1u)) { s->sv[MS_DSRC[n]] = 0.f; continue; }
        if (sw->mask >> n & 1u) {                   /* (patched: its set's volts without it, and the diodes before it there) */
            j0 = s->nv[sw->dnet[n]];
            for (q = 0; q < n; q++)
                if ((lz & d & sw->mask) >> q & 1u && sw->dnet[q] == sw->dnet[n]) j0 += add[q];
            dr = &sw->dr[st][n];
        }
        a = vo - j0 * dr->r * (1.f / MS_DRK[n][0]);   /* (ms20_dsolve's) */
        x = a > 0.f ? ms_d1555t(a, dr) : a;
        s->sv[MS_DSRC[n]] = (vo - x) * MS_DRK[n][1];
        if (sw->mask >> n & 1u) add[n] = sw->dw[st][n] * s->sv[MS_DSRC[n]];
    }
}

/* the ESP at rest, as it is with nothing in it for longer than its slowest capacitor: everything discharged, IC1b high */
static FM1_HOT void ms20_esp_rest(ms20_t *s)
{
    uint32_t i;
    s->esp_v1 = s->esp_c = s->esp_e[0] = s->esp_e[1] = s->esp_fv[0] = s->esp_fv[1] = s->esp_t = s->esp_b = 0.f;
    for (i = 0; i < 4u; i++) s->esp_lc[i] = 0.f;
    for (i = 0; i < 4u; i++) s->esp_hc[i] = 0.f;
    s->esp_ic1 = KT_VSAT;
    s->esp_gate = s->esp_pk = s->esp_pos = 0;
}

/* the block's constants from the knobs (sm, smoothed) and the sets, into s->bk (ms20_render: kept while neither moves).
 * km: the knobs that have moved (bit k of km[k / 32]: its smoothed value or the patch's), nt: the sets made again, all:
 * everything. Each constant is worked out again only when what it is made from has moved (the same, bit for bit, as
 * working them all out) */
#define MS_KM(k) (all || (km[(k) >> 5] >> ((k) & 31u) & 1u))
static FM1_HOT __attribute__((noinline)) void ms20_bk(ms20_t *s, const ms20_patch_t *pt, uint32_t w1, uint32_t w2, const uint32_t *km, uint32_t nt, uint32_t all)
{
    ms20_nets_t *const nets = &s->nets;
    const float *sm = s->sm;
    ms20_bk_t *const bk = &s->bk;
    float e1_g, e2_gd, e2_rd, sus_r, rs1, rs2, pw_v;
    if (MS_KM(P_PORTA)) bk->porta = ms_rc(sm[P_PORTA], 2e6f, 680.f, 0.22e-6f); /* VR10 2 M A + R30 680 into C6 0.22 uF: up to 0.44 s */

    /* The envelope generators (see EG_VTH), their pots and switches for the block. EG1: ATTACK VR28 and the N-channel
     * (gate +15 V, source near ground); RELEASE VR29, R159 / R160's 667 ohms and the P-channel (its source at 10 V). */
    if (MS_KM(P_E1_ATK)) bk->r_e1a = ms_rc(sm[P_E1_ATK], 2e6f, eg_ron(15.f), EG_C38);
    if (MS_KM(P_E1_REL)) bk->r_e1r = ms_rc(sm[P_E1_REL], 2e6f, 1e3f * 2e3f / 3e3f + eg_ron(10.f), EG_C38);
    if (MS_KM(P_E1_DELAY)) {
    bk->e1_ga = 1.f / (EG_R155 + ms_taper(sm[P_E1_DELAY]) * 2e6f); /* R155 + VR27: C39's way up (a conductance) */
    bk->e1_rp = 1.f / (bk->e1_ga + 1.f / EG_R194 + 1.f / EG_R11M);  /* ... and Y's resistance then */
    e1_g = 1.f / EG_R194 + 1.f / (ms_taper(sm[P_E1_DELAY]) * 2e6f + 1.f) + 1.f / EG_R11M;   /* Y's conductance with X down (+1 ohm: a guard, Q20's Vce is a few) */
    bk->e1_dl = eg_dlin(e1_g);
    }
    /* EG2: ATTACK VR33 from 8.87 V behind 278 ohms and the P-channel (source at 8.87 V); RELEASE VR30 and an
     * N-channel. SUSTAIN's wiper (VR31 10 k B, s of the track below it) behind what is above it (R169 4.3 k from +15 V,
     * R168 2.7 k, the track over it) and below it, loaded by R171 + R172: sus volts behind sus_r. DECAY: VR32, R178 1 k,
     * two N-channels (sources near sus) and the wiper's own sus_r. */
    if (MS_KM(P_E2_ATK)) bk->r_e2a = ms_rc(sm[P_E2_ATK], 2e6f, EG_RA + eg_ron(EG_VA), EG_C40);
    if (MS_KM(P_E2_REL)) bk->r_e2r = ms_rc(sm[P_E2_REL], 1e6f, eg_ron(15.f), EG_C40);
    if (MS_KM(P_E2_SUS) || MS_KM(P_E2_DEC)) {
        const float r1 = 4.3e3f * 2.7e3f / 7e3f, v1 = 15.f * 2.7e3f / 7e3f;   /* R169, R168 */
        float lo = sm[P_E2_SUS] * 10e3f, vt = v1 * lo / (r1 + 10e3f), rt = (r1 + 10e3f - lo) * lo / (r1 + 10e3f);
        bk->sus = vt * 200e3f / (200e3f + rt);
        sus_r = rt * 200e3f / (200e3f + rt);
        e2_rd = 1e3f + ms_taper(sm[P_E2_DEC]) * 1e6f + 2.f * eg_ron(15.f - bk->sus);
        bk->r_e2d = 1.f / (1.f + (e2_rd + sus_r) * EG_C40 * MS_FS);
        bk->e2_kw = sus_r / (sus_r + e2_rd);        /* (the decay current's share across sus_r) */
    }
    if (MS_KM(P_E2_HOLD)) {
    e2_gd = ms_taper(sm[P_E2_HOLD]) * 2e6f + 1.f;        /* VR34 (+1 ohm: a guard, with D30 across it at 0) */
    bk->e2_go = 1.f / eg_ron(15.f);                      /* IC23's output channel (pin 2), a conductance */
    bk->e2_gc = 1.f / (e2_gd + 1.f / bk->e2_go);         /* C42's way up: VR34 and the channel */
    e2_gd = 1.f / e2_gd + bk->e2_go;                     /* ... and down, the node between VR34 || D30 and the channel */
    bk->e2_dl = eg_dlin(e2_gd);
    }
    /* The EGs' normals as their inputs load them: EG1 to FREQ (R1 / R2, 667 ohms, into the top of EG1 / EXT), EG1 to
     * CONTROL INPUT (R20 / R21, 6.67 k), EG2 TO VCF (R161 1 k into the EG2 / EXT pots of the filters whose jacks are empty) */
    if (nt || MS_KM(P_FM_EG)) {
    bk->k_freq = ms20_rterm(DST_FREQ, pt);
    bk->k_freq = bk->k_freq / (bk->k_freq + EG_R1VCO);
    }
    bk->k_mvca = MS_TERM[DST_MVCA_CTL][1] / (MS_TERM[DST_MVCA_CTL][1] + EG_RMVCA);
    if (nt || MS_KM(P_HP_EG) || MS_KM(P_LP_EG)) {
        float g = (nets->plug[DST_HP_CUT] ? 0.f : 1.f / ms20_rterm(DST_HP_CUT, pt)) + (nets->plug[DST_LP_CUT] ? 0.f : 1.f / ms20_rterm(DST_LP_CUT, pt));
        bk->k_vcf = 1.f / (1.f + EG_R161 * g);
    }

    /* The modulation generator (see MG_C22): C22's current in each half, through FREQUENCY's divider (VR25 between
     * R147 and R148, off IC15a's +-13.5 V), R154, the conducting FET (Q17 rising, Q18 falling) with its gate's current
     * (R151 / R153), and its part of WAVE FORM (VR26). 0.092 .. 20.07 Hz at WAVE FORM 5. */
    if (sm[P_MG_RATE] != s->blk_k[0] || sm[P_MG_WAVE] != s->blk_k[1]) {   /* (the knobs as they were: the same steps) */
        const float rt = MG_R147 + MG_VR25 + MG_R148;
        float p = sm[P_MG_RATE], w = sm[P_MG_WAVE];
        float lo = MG_R148 + p * MG_VR25, hi = MG_R147 + (1.f - p) * MG_VR25;
        float vth = KT_VSAT * lo / rt, rs = MG_R154 + lo * hi / rt;
        s->blk_k[0] = p;
        s->blk_k[1] = w;
        s->blk_v[0] = ms20_mg_i(vth, rs, w * MG_VR26, 1u) * (1.f / (MG_C22 * MS_FS));          /* volts a sample, rising */
        s->blk_v[1] = ms20_mg_i(vth, rs, (1.f - w) * MG_VR26, 0u) * (1.f / (MG_C22 * MS_FS));
    }

    if (MS_KM(P_HP_PEAK)) bk->be_hp = ms20_peak(sm[P_HP_PEAK]);
    if (MS_KM(P_LP_PEAK)) bk->be_lp = ms20_peak(sm[P_LP_PEAK]);
    /* PW: the comparator's threshold, from 0 V to the top of VR9 (1 M B under R10 300 k from +15 V, R11 100 k across):
     * 3.49 V of the sawtooth's 3.75. Half the cycle down to a sliver of 3.5 % */
    pw_v = 0.5f + sm[P_V1PW] * (3.49f / 7.5f);
    if (MS_KM(P_V1PW)) bk->pw = (uint32_t)(pw_v * 4294967040.f);
    if (MS_KM(P_VOLUME)) {                          /* VOLUME (MS_PH_R): C33's far side to the open wiper; C33 through R119 and the track above */
        float a = ms20_vol_rs(sm[P_VOLUME]), b = ms20_vol_rp(sm[P_VOLUME]);
        bk->vol = b / (a + b);
        bk->vol_k = 1.f / (a * 1e-6f * MS_FS);
    }

    /* A VCO's frequency is its control voltage through the SCALE resistors (100 k x 8, 0.1 %: 800 k .. 100 k) as a
     * current into C2 6200 p (VCO 1) or C11 3000 p (VCO 2): 130.81 Hz a volt at 8' on VCO 1. c1, c2: phase steps a volt.
     * MASTER TUNE: +-15 V through R36 10 M into the FM amplifier (R39 110 k), R40 5.11 k / R38 100: +-3.17 mV on the
     * pair's base, +-0.177 octave. PITCH: +-15 V through R55 75 k onto R47 100: +-20 mV, +-1.115 octave, 21.07 cents a
 * step of 127; here 20 cents exactly (127 / 60 octaves end to end: -12.8 .. +12.6 semitones, 5 % short of the circuit),
 * so that five steps are a semitone and the FM-1's knob can land on intervals (flat20.c: turn). */
    if (MS_KM(P_V1SCALE) || MS_KM(P_TUNE))
        bk->c1 = ms_exp2(22.6029f + ((float)(pt->p[P_V1SCALE] >> 5) - 2.f) + (sm[P_TUNE] - 0.5039f) * 0.3536f);
    if (MS_KM(P_V2SCALE) || MS_KM(P_TUNE) || MS_KM(P_V2PITCH))
        bk->c2 = ms_exp2(22.6029f + ((float)(pt->p[P_V2SCALE] >> 5) - 1.f) + (sm[P_TUNE] - 0.5039f) * 0.3536f
                   + (sm[P_V2PITCH] - 64.f / 127.f) * (127.f / 60.f));
    if (MS_KM(P_V1SCALE)) bk->voff1 = ms20_voff((pt->p[P_V1SCALE] >> 5) & 3u, 2u);
    if (MS_KM(P_V2SCALE)) bk->voff2 = ms20_voff((pt->p[P_V2SCALE] >> 5) & 3u, 1u);
    /* FM: 1 V on a knob at 10 is 1.1 * 100 / 5210 = 21.1 mV on the base: 1.178 octaves (17.92 mV an octave at 300 K) */
    if (MS_KM(P_FM_MG)) bk->a_fm_mg = ms_amount(sm[P_FM_MG], 1.f) * 1.178f;
    if (MS_KM(P_FM_EG)) bk->a_fm_eg = ms_amount(sm[P_FM_EG], 1.f) * 1.178f;
    /* The cutoffs. CUTOFF's +-15 V through 470 k, the two intensity pots through 100 k each, summed on 10 k (R95),
     * times 22.3 (R94 100 k, R97 4.7 k) into the KORG35's control pin. The chip turns that into octaves; how many a
     * volt depends on the chip (0.91 here: a vintage MS-20's low-pass sings from 13 Hz at 0, and the adjustment
     * procedure puts 5 at 500 Hz). So CUTOFF spans +-5.27 octaves around 500 Hz, and 1 V on EG2 / EXT at 10 is
     * 1.65 octaves (Korg's sheet: "2 oct / V"). CUTOFF's wiper is loaded by its 470 k: a little bow in the scale. */
    if (MS_KM(P_HP_CUT)) bk->hp_base = MS20_CUT_SPAN * (2.f * sm[P_HP_CUT] - 1.f) / (1.f + 0.2128f * sm[P_HP_CUT] * (1.f - sm[P_HP_CUT]));
    if (MS_KM(P_LP_CUT)) bk->lp_base = MS20_CUT_SPAN * (2.f * sm[P_LP_CUT] - 1.f) / (1.f + 0.2128f * sm[P_LP_CUT] * (1.f - sm[P_LP_CUT]));
    if (MS_KM(P_HP_MG)) bk->a_hp_mg = ms_amount(sm[P_HP_MG], 1.081f) * MS20_CUT_OCTV;
    if (MS_KM(P_HP_EG)) bk->a_hp_eg = ms_amount(sm[P_HP_EG], 1.081f) * MS20_CUT_OCTV;
    if (MS_KM(P_LP_MG)) bk->a_lp_mg = ms_amount(sm[P_LP_MG], 1.081f) * MS20_CUT_OCTV;
    if (MS_KM(P_LP_EG)) bk->a_lp_eg = ms_amount(sm[P_LP_EG], 1.081f) * MS20_CUT_OCTV;
    /* The mixer: each VCO's level pot (100 k A) is fed from its waveform's source resistance and loaded by the
     * mixer's 100 k. The sawtooths come through 100 k (R4), the others from dividers of a few k */
    rs1 = w1 == 0 ? 0.0909f : w1 == 1 ? 1.f : w1 == 2 ? 0.0637f : 0.01f;
    rs2 = w2 == 0 ? 1.f : w2 == 3 ? 0.041f : 0.0637f;
    if (MS_KM(P_MIX1) || MS_KM(P_V1WAVE)) bk->lv1 = ms_level(sm[P_MIX1], rs1);
    if (MS_KM(P_MIX2) || MS_KM(P_V2WAVE)) bk->lv2 = ms_level(sm[P_MIX2], rs2);

    /* The external signal processor (KLM-129). The first amplifier (ms20_esp_rin, _rf: SIGNAL LEVEL) and C17 across its
     * feedback (3.2 kHz at 10, higher below), then C15 / C16, then x22 (R50 10 k, R49 220 k), each clipping at its
     * rails. LOW CUT and HIGH CUT: ms20_esp_lc, _hc (see ESP_R55); the frequency-to-voltage converter's smoothing
     * (0.056 uF, 10 k + VR6's other gangs) follows LOW CUT. It runs while anything is plugged into it, in or out (with
     * nothing in SIGNAL IN, IC7's input is open: the ESP at rest, TRIG OUT high); with nothing, it is set at rest. */
    if (MS_KM(P_ESP_LEVEL)) {
        float rf = ms20_esp_rf(sm[P_ESP_LEVEL]);
        bk->esp_g = rf / ms20_esp_rin(sm[P_ESP_LEVEL]);
        bk->esp_k17 = 1.f / (1.f + rf * 100e-12f * MS_FS);
    }
    if (sm[P_ESP_LOW] != s->blk_k[2] || sm[P_ESP_HIGH] != s->blk_k[3]) {
        s->blk_k[2] = sm[P_ESP_LOW];
        s->blk_k[3] = sm[P_ESP_HIGH];
        ms20_esp_filters(&s->espf, sm[P_ESP_LOW], sm[P_ESP_HIGH]);
    }
    if (MS_KM(P_ESP_THR)) ms20_esp_thr(sm[P_ESP_THR], &bk->esp_vw, &bk->esp_kw);
    if (all) bk->esp_d4 = ms_d1555_r(ESP_RD4);
    if (MS_KM(P_ESP_CV)) bk->esp_adj = (1.f + 10.f * ms_taper(sm[P_ESP_CV])) * (1.f / 11.47f); /* CV ADJUST: VR4 10 k A over R38 1 k, R36 470 above */
    s->bk_ok = 1;
}
#undef MS_KM

/* n mono samples at 44.1 kHz into out: what reaches the mixer, LINE OUT (SIGNAL OUT unless a plug is in it), / MS_VFS.
 * fr: the player, a word a frame (ms20_frame) */
static FM1_HOT void ms20_run(ms20_t *s, const ms20_patch_t *pt, const uint32_t *fr, float *out, uint32_t n)
{
    /* the half-band decimator: 23 taps (Kaiser 7), -0.3 dB at 16 kHz, -50 dB from 30 kHz (what folds below 14 kHz) */
    static FM1_HOTDATA const float HB[6] = {0.3098484f, -0.0830214f, 0.0314702f, -0.0105175f, 0.0024218f, -0.0001716f};
    static FM1_HOTDATA const float MG_DIV[13] = {
        0.0625f, 0.125f, 0.25f, 0.5f, 0.66666667f, 1.0f, 1.33333333f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f
    };
    ms20_nets_t *const nets = &s->nets;
    const ms20_bk_t *const bk = &s->bk;
    float *sm = s->sm;
    float kbd = 1.f, kg, porta, r_e1a, r_e1r, r_e2a, r_e2d, r_e2r, e1_ga, e1_rp, e2_go, e2_gc, sus, k_freq, k_mvca, k_vcf, mg_su, mg_sd, be_hp, be_lp, vol, vol_k;
    float c1, c2, e2f, hp_base, lp_base, a_fm_mg, a_fm_eg, a_hp_mg, a_hp_eg, a_lp_mg, a_lp_eg, lv1, lv2, sc = 0.f, sc2 = 0.f, voff1, voff2;
    const ms20_espf_t *const espf = &s->espf;
    float e2_kw, egw;
    float vo1s = 0.f, esp_g, esp_k17, esp_vw, esp_kw, esp_adj, wheel_v = (float)((int32_t)(fr[0] >> MS_FR_WSH & 255u) - 127) * (5.f / 127.f);
    uint32_t i, w1 = pt->p[P_V1WAVE] >> 5, w2 = pt->p[P_V2WAVE] >> 5, pw, esp_on, kgate = 0, bsw = fr[0] & MS_FR_BTN ? 8u : 0u;
    uint32_t wfr = ~fr[0];                          /* (the player's word the frame before: none at the first) */
    uint32_t ph1 = s->ph1, ph2 = s->ph2, d11 = s->kt18 > 0.f, d14 = !s->mg_up, d1 = s->esp_ic1 > 0.f, dpm, d1s = 0, wlo, wlo_pq = 0, chg, egs, egp, shs;
    uint32_t sca, scb, sct, scd, scn, scw, scwn, scz, v2q, v2i1 = 0, v2i2 = 0, km[2] = {0u, 0u}, kmv[2] = {0u, 0u}, kall;
    uint8_t eg1k, eg2l, eg2g;
    /* C17's step a sample (see KT_VSAT): it sees R85 to IC13 and R84 + R83 to IC18, so e^(-1 / (fs C17 (R85 || 11 M))) */
    const float kt_e = ms_exp2(-1.442695f / (MS_FS * KT_C17 * (KT_R85 * (KT_R84 + KT_R83) / (KT_R85 + KT_R84 + KT_R83))));
    float kt13t = KT_VSAT;                          /* where the keys take IC13 (each frame's, below) */

    chg = ms20_nets_mk(s, pt, wheel_v, d11 | d14 << 1 | d1 << 2 | bsw);   /* (the sets: made again only if the patch has
                                                       changed; the wheel's jack at its place at the call's first frame) */
    dpm = s->nsw.mask & s->nsw.rd & 7u;            /* (the diode outputs solved with the sets: patched, their set read) */
    wlo = nets->onet[SRC_SIGNAL] != 255u && nets->plug[DST_LINE_OUT] && nets->net[DST_LINE_OUT] == nets->onet[SRC_SIGNAL];
    if (wlo && nets->onet[SRC_PHONES] == nets->onet[SRC_SIGNAL]) {
        uint32_t m = nets->onet[SRC_SIGNAL], q;
        for (q = 1; q <= nets->nout[m]; q++)
            if (nets->out[m][q] == SRC_PHONES) { wlo_pq = q; break; }
    }
    kg = n == 32u ? 32.f * (1.f / 900.f) : 1.f - ms20_glide(s, n);   /* the knobs' glide over the call (MS_GLIDE_L2; 32 frames:
                                                       32 / 900 exactly, as before the glide went by the frame) */
    kall = !s->ok || !s->bk_ok || s->kn != n;      /* (a knob that stood still last time, where it was in the patch, stands
                                                       still again with the same step: not worked out) */
    s->kn = (uint16_t)n;
    for (i = 0; i < MS_NPARAM; i++) {
        union { float f; uint32_t u; } a, b;
        uint32_t raw = ms20_knob(pt, i), bit = 1u << (i & 31u);
        float want;
        if (!kall && raw == s->kraw[i] && !(s->kmv[i >> 5] & bit) && s->kcor[i] == 0.f) continue;
        want = (float)raw * (1.f / (float)MS_KNOB_MAX);   /* (f 0: exactly p / 127, as ever) */
        a.f = sm[i];
        b.f = s->ok ? sm[i] + (want - sm[i]) * kg + s->kcor[i] : want;
        s->kcor[i] = 0.f;
        if (a.u != b.u) kmv[i >> 5] |= bit;         /* (a knob moving: the block's constants with it, ms20_bk) */
        if (a.u != b.u || raw != s->kraw[i]) km[i >> 5] |= bit;
        sm[i] = b.f;
        s->kraw[i] = (uint16_t)raw;
    }
    s->kmv[0] = kmv[0];
    s->kmv[1] = kmv[1];

    s->ok = 1;
    if (chg || km[0] || km[1] || kall) ms20_bk(s, pt, w1, w2, km, chg, kall);   /* (the knobs or the sets have moved) */
    porta = bk->porta; r_e1a = bk->r_e1a; r_e1r = bk->r_e1r; r_e2a = bk->r_e2a; r_e2d = bk->r_e2d; r_e2r = bk->r_e2r;
    e1_ga = bk->e1_ga; e1_rp = bk->e1_rp; e2_go = bk->e2_go; e2_gc = bk->e2_gc; sus = bk->sus; e2_kw = bk->e2_kw;
    k_freq = bk->k_freq; k_mvca = bk->k_mvca; k_vcf = bk->k_vcf;
    be_hp = bk->be_hp; be_lp = bk->be_lp; vol = bk->vol; vol_k = bk->vol_k; pw = bk->pw;
    c1 = bk->c1; c2 = bk->c2; voff1 = bk->voff1; voff2 = bk->voff2; a_fm_mg = bk->a_fm_mg; a_fm_eg = bk->a_fm_eg;
    hp_base = bk->hp_base; lp_base = bk->lp_base; a_hp_mg = bk->a_hp_mg; a_hp_eg = bk->a_hp_eg; a_lp_mg = bk->a_lp_mg;
    a_lp_eg = bk->a_lp_eg; lv1 = bk->lv1; lv2 = bk->lv2; esp_g = bk->esp_g; esp_k17 = bk->esp_k17; esp_vw = bk->esp_vw;
    esp_kw = bk->esp_kw; esp_adj = bk->esp_adj;
    mg_su = s->blk_v[0];
    mg_sd = s->blk_v[1];
    if (s->mg_midi_en && s->mg_midi_hz > 0.f) {
        uint32_t div_idx = ((uint32_t)pt->p[P_MG_RATE] * 13u) >> 7;
        float f_want, denom;
        if (div_idx > 12u) div_idx = 12u;
        f_want = ms_clamp(s->mg_midi_hz * MG_DIV[div_idx] * 0.97f, 0.05f, 40.f);   /* (3 % slow: the beat grid's reset (flat20.c: clk_mg)
                                                           cuts each cycle's end, never finds a new one begun) */
        denom = mg_su * mg_sd * MS_FS;
        if (denom > 0.f) {
            float scale = f_want * (2.f * MG_TH * (mg_su + mg_sd)) / denom;
            mg_su *= scale;
            mg_sd *= scale;
        }
    }
    {                                               /* the S&H standing still: nothing in its input, and a step to 0 V leaves it
                                                       where it is (clock or no clock: the same) */
        union { float f; uint32_t u; } a, b;
        a.f = s->sh;
        b.f = s->sh + (0.f - s->sh) * 0.137f;
        shs = !nets->plug[DST_SH_IN] && a.u == b.u;
        if (shs) s->sv[SRC_SH] = s->sh;
    }
    {                                               /* the EGs' parts standing still (see EG_R161): one sample of each, tried */
        union { float f; uint32_t u; } a, b;
        uint8_t e1g = s->e1g, st = s->e2_st;
        eg1k = s->e1g;
        eg2l = s->e2l;
        eg2g = s->e2g;
        egs = 0;
        a.f = b.f = s->c39;
        eg1_delay(&b.f, &e1g, s->gate1, e1_ga, e1_rp, &bk->e1_dl);
        if (a.u == b.u && e1g == s->e1g) egs |= 1u;
        a.f = b.f = s->c43;
        egp = eg2_edge(&b.f, s->gate2);
        if (a.u == b.u) egs |= 2u;
        a.f = s->e1;
        b.f = eg1_step(s->e1, eg1k, r_e1a, r_e1r);
        if (a.u == b.u) egs |= 4u;
        a.f = b.f = s->e2;
        egw = eg2_step(&b.f, &st, eg2l, eg2g, sus, e2_kw, r_e2a, r_e2d, r_e2r);
        if (a.u == b.u && st == s->e2_st) egs |= 8u;
    }

    /* the ESP (ms20_bk) runs while anything is plugged into it, in or out; with nothing, it is set at rest */
    esp_on = nets->plug[DST_ESP_IN] || nets->onet[SRC_ESP_AMP] != 255u || nets->onet[SRC_ESP_BPF] != 255u
          || nets->onet[SRC_ESP_FV] != 255u || nets->onet[SRC_ESP_ENV] != 255u || nets->onet[SRC_ESP_TRIG] != 255u;
    if (!esp_on) ms20_esp_rest(s);
    /* the scope's settings as the main loop left them (it runs between renders, not in one), its place in the record
     * kept here and put back at the end; the empty diode outputs' volts worked out for it only if it shows one */
    sca = s->scope_src[0];
    scb = s->scope_src[1];
    sct = s->scope_trig;
    scd = s->scope_div;
    scn = s->scope_n;
    scw = s->scope_w;
    scwn = s->scope_wn;
    scz = dpm != 7u && (sca == SRC_KBD_TRIG || sca == SRC_MG_RECT || sca == SRC_ESP_TRIG || scb == SRC_KBD_TRIG
                        || scb == SRC_MG_RECT || scb == SRC_ESP_TRIG);
    /* VCO 2 heard nowhere (its level at 0, its jack empty, not on the scope): its phase turns, its wave is not worked
     * out. When it is heard again, its output as it was at the last sample (a cable reads that: a sample late) first,
     * from that sample's phases, steps and settings */
    v2q = n && lv2 == 0.f && nets->onet[SRC_VCO2] == 255u && sca != SRC_VCO2 && scb != SRC_VCO2;
    if (!v2q && s->v2q) {
        uint32_t qw = s->v2w, q1 = s->ph1, q2 = s->ph2, qi1 = s->v2i[0], qi2 = s->v2i[1];
        float q;
        if (qw == 0u) q = ms_saw(q2, qi2) * 3.75f;
        else if (qw == 1u) q = ms_pulse(q2, qi2, 0x80000000u) * 0.86f;
        else if (qw == 2u) q = ms_pulse(q2, qi2, 0xDC560000u) * 0.86f;
        else q = 0.0385f - 0.6535f * ms_pulse(q1, qi1, s->v2i[2]) * ms_pulse(q2, qi2, 0x80000000u);
        s->sv[SRC_VCO2] = q;
    }
    if (n) s->v2q = (uint8_t)v2q;

    uint32_t smask = 0u, sync_plug = nets->plug[DST_SYNC_OUT];
    s->sync_on = s->sync_en;                        /* (a cable in SYNC OUT * with it OFF: nothing; a preset cannot take the left
                                                       channel) */
    if (!sync_plug) s->sync_hi = 1;
    for (i = 0; i < 2u * n; i++) {
        float v_tb, v_freq, cv, cv2, fm, o1, o2, sq1, x, y, e1v, vw, white, pink, f, u, vx, wv;
        uint32_t inc1, inc2, g1, g2;

        /* the player at this frame (both its samples): the keys, the wheel, the switch; worked out at the call's first
         * frame and where the word changes (the same word: the same of each) */
        if (!(i & 1u) && fr[i >> 1] != wfr) {
            uint32_t w = fr[i >> 1], b = w & MS_FR_BTN ? 8u : 0u;
            wfr = w;
            kgate = (w & MS_FR_GATE) != 0u;
            kt13t = (kgate ? KT_LADDER : 0.f) > KT_VREF ? -KT_VSAT : KT_VSAT;
            if (s->kt_sg != kgate) s->kt_still = 0;   /* (the keys have moved: the trigger with them. Only kt_sg = kgate is
                                                       ever written while the gate stands: once is enough) */
            kbd = ms_kb_hi[(w & MS_FR_NOTE) >> 8] * ms_kb_lo[w & 255u];   /* the keyboard's volts (ms_kb_hi) */
            wheel_v = (float)((int32_t)(w >> MS_FR_WSH & 255u) - 127) * (5.f / 127.f);
            if (b != bsw) {                         /* the switch, closed or opened: its set's row (if it is patched) */
                bsw = b;
                ms20_nets_sel(s, d11 | d14 << 1 | d1 << 2 | bsw);
            }
        }

        /* the modulation generator */
        if (s->mg_up) {
            s->mg += mg_su;
            if (s->mg >= MG_TH) { s->mg = MG_TH - (s->mg - MG_TH) * (mg_sd / mg_su); s->mg_up = 0; }
        } else {
            s->mg -= mg_sd;
            if (s->mg <= -MG_TH) { s->mg = -MG_TH + (-MG_TH - s->mg) * (mg_su / mg_sd); s->mg_up = 1; }
        }
        if ((s->mg_up == 0u) != d14) {             /* IC15a turns: D14 with it, J7's resistance, the set it is in */
            d14 = !d14;
            ms20_nets_sel(s, d11 | d14 << 1 | d1 << 2 | bsw);
        }

        /* The noise generator (ms20_noise: TR3's junction through TR2 and IC4, 5 V p-p at W.NOISE). "Pink" is IC4's
         * output through R35 6.8 k into an integrator leaking through R28 220 k (C2 0.022 uF): 6 dB an octave from 33 Hz on, not 3. */
        white = ms20_noise(s);
        u = (white * (NZ_R28 / NZ_R35) - s->pk) * NZ_GK;        /* (trapezoidal; s->pk its state) */
        pink = u + s->pk;
        s->pk = pink + u;
        pink = ms_clamp(-pink, -13.5f, 13.5f);

        /* The keyboard's trigger (see KT_VSAT): a key on the ladder (the lowest is 1.69 V, over IC13's 0.441 V: every
         * key is a key; FLAT-20's notes under the keyboard's lowest C are taken as keys the same) swings IC13, whose
         * output charges C17 through R85; IC18 reads C17 through R84 with R83's hysteresis. Both outputs slew. */
        if (!s->kt_still && s->kt13 == kt13t) {    /* (IC13 where the keys put it: C17 alone moving, IC18 perhaps) */
            union { float f; uint32_t u; } a17, b17;
            float v18 = s->kt18, t;
            a17.f = s->kt17;
            t = (s->kt13 * (KT_R84 + KT_R83) + v18 * KT_R85) * (1.f / (KT_R85 + KT_R84 + KT_R83));
            s->kt17 = t + (s->kt17 - t) * kt_e;
            t = s->kt17 * KT_R83 + v18 * KT_R84 > 0.f ? KT_VSAT : -KT_VSAT;
            if (t != v18) {
                s->kt18 = v18 + ms_clamp(t - v18, -KT_SLEW, KT_SLEW);
                if ((s->kt18 > 0.f) != d11) {
                    d11 = !d11;
                    ms20_nets_sel(s, d11 | d14 << 1 | d1 << 2 | bsw);
                }
            } else {
                b17.f = s->kt17;
                if (a17.u == b17.u) { s->kt_still = 1; s->kt_sg = (uint8_t)(kgate != 0u); }
            }
        } else if (!s->kt_still) {
            union { float f; uint32_t u; } a13, a17, a18, b13, b17, b18;
            float v18 = s->kt18, t;
            a13.f = s->kt13;
            a17.f = s->kt17;
            a18.f = v18;
            t = kt13t;
            s->kt13 += ms_clamp(t - s->kt13, -KT_SLEW, KT_SLEW);
            t = (s->kt13 * (KT_R84 + KT_R83) + v18 * KT_R85) * (1.f / (KT_R85 + KT_R84 + KT_R83));
            s->kt17 = t + (s->kt17 - t) * kt_e;
            t = s->kt17 * KT_R83 + v18 * KT_R84 > 0.f ? KT_VSAT : -KT_VSAT;   /* pin 5 (times R83 + R84) against pin 6, 0 V */
            s->kt18 = v18 + ms_clamp(t - v18, -KT_SLEW, KT_SLEW);
            if ((s->kt18 > 0.f) != d11) {           /* D11 turns: TRIG OUT's resistance changes, so does the set it is in */
                d11 = !d11;
                ms20_nets_sel(s, d11 | d14 << 1 | d1 << 2 | bsw);
            }
            b13.f = s->kt13;
            b17.f = s->kt17;
            b18.f = s->kt18;
            if (a13.u == b13.u && a17.u == b17.u && a18.u == b18.u) { s->kt_still = 1; s->kt_sg = (uint8_t)(kgate != 0u); }
        }
        /* the triggers. TRIG IN's switch puts R80 (IC18) on its tip, EG1 TRIG IN's puts TRIG IN's tip on its own (so with
         * EG1 TRIG IN empty, EG1 reads TRIG IN's net, and that net carries EG1's input: ms20_rterm) */
        g2 = nets->plug[DST_TRIG] ? MS_JV(DST_TRIG) < MS_VTRIG : s->kt18 < (nets->plug[DST_EG1_TRIG] ? KT_TH1 : KT_TH2);
        g1 = MS_TRIG(DST_EG1_TRIG, g2);
        /* EG1's DELAY (eg1_delay) */
        if (!(egs & 1u) || g1 != s->gate1) {
            egs &= ~1u;
            eg1_delay(&s->c39, &s->e1g, g1, e1_ga, e1_rp, &bk->e1_dl);
        }
        /* EG2's input, HOLD and the edge pulse (see EG_C40; eg2_edge) */
        {
            uint32_t pulse = egp;
            if (!(egs & 2u) || g2 != s->gate2) {
                egs &= ~2u;
                pulse = eg2_edge(&s->c43, g2);
            }
            /* C42: IC23 pin 2 (n1 inverted) high charges it through VR34; low, VR34 and D30 together empty it into the
             * output's channel (eg_ron at 15 V); u the volts across them. R190 + R188 (11 M) to the Schmitt's output,
             * its other load */
            if (!g2)
                s->c42 += ((15.f - s->c42) * e2_gc - (s->c42 - (s->e2nb ? 15.f : 0.f)) * (1.f / EG_R11M))
                          * (1.f / (EG_C42 * MS_FS));
            else {
                float u = eg_diode(&bk->e2_dl, s->c42 * e2_go);
                s->c42 -= ((s->c42 - u) * e2_go + (s->c42 - (s->e2nb ? 15.f : 0.f)) * (1.f / EG_R11M)) * (1.f / (EG_C42 * MS_FS));
            }
            s->e2nb = (uint8_t)(pulse || s->c42 > (s->e2nb ? 6.75f : 8.25f));
            /* the gate: its rising edge sets Q21's latch through C41; low, D26 clears it; Q21 ends the attack at 5.42 V */
            if (s->e2nb) s->e2l = 0;
            else if (!s->e2g) s->e2l = 1;
            if (s->e2l && s->e2 >= EG_TH2) s->e2l = 0;
            s->e2g = (uint8_t)!s->e2nb;
        }
        s->gate1 = (uint8_t)g1;
        s->gate2 = (uint8_t)g2;

        /* EG1 and EG2 (eg1_step, eg2_step) */
        if (!(egs & 4u) || s->e1g != eg1k) {
            egs &= ~4u;
            s->e1 = eg1_step(s->e1, s->e1g, r_e1a, r_e1r);
        }
        vw = egw;
        if (!(egs & 8u) || s->e2l != eg2l || s->e2g != eg2g) {
            egs &= ~8u;
            vw = eg2_step(&s->e2, &s->e2_st, s->e2l, s->e2g, sus, e2_kw, r_e2a, r_e2d, r_e2r);
        }
        e1v = s->e1 * 5.f - 5.f;                    /* EG1 as the VCOs get it (IC18b, R1 1 k / R2 2 k): -5 V at rest, 0 V at the top */
        /* EG2 reaches the filters' EG2 / EXT knobs and REV OUT through IC20a: EG2 minus SUSTAIN's wiper. With SUSTAIN
         * up, CUTOFF is where the filter sits while a key is held; before and after, it is below */
        e2f = s->e2 - vw;

        /* The keyboard's voltage reaches C6 through PORTAMENTO and a FET (Q23) that conducts while Q13 is off, which is
         * while IC13's output is low (KT_Q13: a key is down): a glide stops where it is when the key is let go, and
         * the pitch is held there. */
        if (s->kt13 < KT_Q13)
            s->cv += (kbd - s->cv) * porta;

        /* the panel's voltages */
        s->sv[SRC_KBD_CV] = s->cv;
        s->sv[SRC_KBD_TRIG] = 0.f;                  /* (D11: solved with the sets, below) */
        s->sv[SRC_MG_TRI] = s->mg;
        s->sv[SRC_MG_RECT] = 0.f;                   /* (D14: solved with the sets, below) */
        s->sv[SRC_ESP_TRIG] = 0.f;                  /* (D1: the same) */
        s->sv[SRC_EG1] = e1v + 5.f;                 /* EG1 OUT (IC18b, R19 1 k, R18 2 k to +15 V) and the panel's legend: 0 V, up to +5 V */
        s->sv[SRC_EG1_REV] = -e1v;                  /* IC18a, R164 / R165: C38's half, +5 V at rest, down to 0 V */
        s->sv[SRC_EG2_REV] = -e2f;                  /* IC20a, R170: SUSTAIN at 0, 0 V down to -5.42 V */
        s->sv[SRC_WHITE] = white;
        s->sv[SRC_PINK] = pink;
        s->wheel += (wheel_v - s->wheel) * 0.00075f;   /* its steps (an encoder's detents, a MIDI CC) slewed: 15 ms */
        s->sv[SRC_WHEEL] = s->wheel;
        s->sv[SRC_BUTTON] = 0.f;                    /* (a contact to ground: ms20_nets) */
        if (s->midi_clk_rem) { s->midi_clk_rem--; s->sv[SRC_MIDI_CLK] = 0.f; }
        else s->sv[SRC_MIDI_CLK] = 5.f;
        /* every set of joined jacks settles: the plugged inputs' voltages for this sample (the outputs set later in the
         * sample, S&H to VCO 2, count with last sample's: a cable is a sample long) */
        {
            uint32_t k, q, n1 = nets->n1;
            float *const nv = s->nv;
            for (k = 0; k < n1; k++) nv[k] = nets->c[k] + nets->w1[k] * s->sv[nets->o1[k]];   /* (one output) */
            for (; k < nets->nnet; k++) {
                const float *wk = nets->w[k];
                const uint8_t *ok = nets->out[k];
                uint32_t no = nets->nout[k];
                float v2 = nets->c[k];
                for (q = 1; q <= no; q++) v2 += wk[q] * s->sv[ok[q]];
                nv[k] = v2;
            }
            /* MG OUT's rectangle (J7, see MG_C22), IC15a high: 13.5 V through D14 and R145, R146 to ground (ms20_dout;
             * nothing in J7: 7 k, 1.84 mA, 0.594 V, 4.98 V). ESP TRIG OUT (J30, see ESP_R9), IC1b's output through D1
             * and R9, R34 */
            if (d11 && (dpm & 1u)) ms20_dout(s, nv, 0u, s->kt18, KT_K81);   /* KBD TRIG OUT: IC18, D11, R82, R81 */
            if (d14 && (dpm & 2u)) ms20_dout(s, nv, 1u, KT_VSAT, MG_K146);
            if (d1 && (dpm & 4u)) ms20_dout(s, nv, 2u, s->esp_ic1, ESP_K34);   /* (the rest: ms20_dlazy) */
            d1s = d1;
            vo1s = s->esp_ic1;
            /* INITIAL GAIN (J22): D22 into node B, solved here as the set it is in sees it: the set's own voltage vn
             * behind its resistance rn, then the diode, then node B: R125 to EG2, R122 to ground and R124 to the base
             * (at Vbe), 83.3 k to vb0. A - x = (rn + 83.3 k) Is (exp(x / nVT) - 1), A = vn - vb0, x D22's volts
             * (ms_d1555t; d22_r for the set's rn, d22_rg). Every input in the set sees the diode's current through rn. */
            if (nets->plug[DST_GAIN]) {
                uint32_t m = nets->net[DST_GAIN];
                float gs = nets->w[m][0];
                if (gs > 0.f) {
                    const float rb = 1.f / (1.f / 100e3f + 1.f / 1e6f + 1.f / VCA_RB);   /* R125, R122, R124 */
                    float a = nv[m] - rb * (s->e2 * (1.f / 100e3f) + s->vca_vbe * (1.f / VCA_RB));
                    if (a != s->d22_a || gs != s->d22_g) {   /* (the same volts across the same: the same current) */
                        s->d22_a = a;
                        s->d22_g = gs;
                        s->d22_i = 0.f;
                        if (a > 0.f) {
                            if (gs != s->d22_rg) { s->d22_rg = gs; s->d22_r = ms_d1555_r(1.f / gs + rb); }
                            s->d22_i = (a - ms_d1555t(a, &s->d22_r)) * s->d22_r.ir;
                        }
                    }
                    if (s->d22_i != 0.f) nv[m] -= s->d22_i / gs;
                } else {
                    s->d22_i = 0.f;
                    s->d22_a = -1e30f;                  /* (none: worked out again when it is in a set) */
                }
            } else {
                s->d22_i = 0.f;
                s->d22_a = -1e30f;
            }
            if (sync_plug) {
                float sv = nv[nets->net[DST_SYNC_OUT]];
                if (s->sync_hi && sv < 2.0f) { s->sync_hi = 0; s->sync_rem = 110u; }
                else if (!s->sync_hi && sv > 2.5f) s->sync_hi = 1;
            }
        }

        /* "Sample and hold": a FET (F1) between a buffer and C1 0.1 uF, on while CLOCK IN is above 1.36 V (R6 10 k /
         * R9 1 k), which it is with nothing plugged in (R38 220 k to +15 V): it follows the input (through R4 470 and
         * the FET, 2 kHz) while the clock is high and holds while it is low. */
        if (!shs) {                                 /* (standing still: see the block's start) */
            if (!nets->plug[DST_SH_CLOCK] || s->nv[nets->net[DST_SH_CLOCK]] > 1.36f)
                s->sh += (MS_IN(DST_SH_IN, 0.f) - s->sh) * 0.137f;
            s->sv[SRC_SH] = s->sh;
        }

        /* The modulation VCA: -0.75, then a photocell as the next amplifier's input resistor, lit by an LED whose
         * current is 0.94 mA a volt of CONTROL from 0.18 V up (TR1, R26 1 k, R27 33 k): 4.52 mA at 5 V. CONTROL is wired
         * to EG1 (0 V at rest, +5 V at the top, behind R20 / R21's 6.67 k: 4.71 V reach the input, k_mvca). TR1
         * saturates where its collector (15 V less the LED's 1.97 V and R24 1 k's drop) comes down to its emitter:
         * 6.7 mA, 1.49 of 5 V's, from 7.4 V of CONTROL (the KBD CV's top notes).
         * The photocoupler is Hamamatsu's P873-G35-201B (parts list); its data sheet's figure 5 (the cell's resistance
         * against the LED's current, 0.1 to 20 mA) is log10 R = 1.284 - 1.0252 L + 0.1473 L^2 (R in k, L = log10 mA).
         * The amplifier's gain is its feedback over R, trimmed (VR2) to pass a signal as it is at 5 V: at c of 5 V's
         * current, 2 ^ (l (0.8322 - 0.04434 l)), l = log2 c. Its slowness (3 ms on, 40 ms off) is a CdS cell's,
         * not from the data sheet (which times it only at 20 mA). */
        if (nets->plug[DST_MVCA_IN]) {
            float c = MS_IN(DST_MVCA_CTL, s->e1 * 5.f * k_mvca), want, d;
            c = ms_clamp(c * 0.2072f - 0.0363f, 0.f, 1.49f);      /* the LED's current, of what 5 V gives */
            if (c != s->mvca_c) {                   /* (CONTROL standing still: the same gain) */
                s->mvca_c = c;
                s->mvca_g = ms20_mvca_g(c);
            }
            want = s->mvca_g;
            d = want - s->mvca;
            s->mvca += d * (d > 0.f ? 0.003773f : 0.0002834f);
            s->sv[SRC_MVCA] = ms_clamp(s->nv[nets->net[DST_MVCA_IN]] * s->mvca, -13.5f, 13.5f);
        }

        /* the external signal processor */
        if (esp_on) {
            float a, b, r, k, h;
            s->esp_v1 += (-MS_IN(DST_ESP_IN, 0.f) * esp_g - s->esp_v1) * esp_k17;   /* (inverting; C17 across the feedback) */
            s->esp_v1 = ms_clamp(s->esp_v1, -13.5f, 13.5f);
            s->esp_c += (s->esp_v1 - s->esp_c) * 0.00227f;  /* C15 / C16 (0.5 uF) into R50 10 k: 32 Hz */
            a = ms_clamp(-22.f * (s->esp_v1 - s->esp_c), -13.5f, 13.5f);   /* R49 220 k / R50 10 k, inverting again */
            s->sv[SRC_ESP_AMP] = a * (2.7e3f / 24.7e3f);   /* R47 22 k over R46 2.7 k */
            b = ms20_esp_lc(s->esp_lc, a * ESP_KS, espf);  /* R55 / R56, LOW CUT (IC6a) */
            b = ms20_esp_hc(s->esp_hc, b, espf);           /* HIGH CUT: IC6b */
            b = ms20_esp_hc(s->esp_hc + 2, b, espf);       /* IC5a */
            s->sv[SRC_ESP_BPF] = b * (2.7e3f / 12.7e3f);   /* R39 10 k over R40 2.7 k */
            /* the envelope follower (ms20_esp_env), off IC7's output; IC1a (pins 1-3) twice C1, at most its rails. ENV
             * OUT: half of that (R11 over R35, 2.7 k each) */
            r = ms_clamp(2.f * ms20_esp_env(s->esp_e, a, &bk->esp_d4), -KT_VSAT, KT_VSAT);
            s->sv[SRC_ESP_ENV] = r * 0.5f;
            {                                       /* TRIG: IC1b, pin 5 (THRESHOLD and R19 from pin 7) against pin 6; it slews */
                float v = s->esp_ic1, t = esp_vw + esp_kw * v > r ? KT_VSAT : -KT_VSAT;
                s->esp_ic1 = v + ms_clamp(t - v, -KT_SLEW, KT_SLEW);
                s->esp_gate = s->esp_ic1 < 0.f;     /* (its lamp: lit while pin 7 is low) */
                if ((s->esp_ic1 > 0.f) != d1) {     /* D1 turns: TRIG OUT's resistance changes, so does the set it is in */
                    d1 = !d1;
                    ms20_nets_sel(s, d11 | d14 << 1 | d1 << 2 | bsw);
                }
            }
            s->esp_pk = r > ESP_PEAK;               /* PEAK: TR5 (see ESP_R9) */
            /* F-V: a voltage proportional to the frequency, as the VCOs want it. IC2 (pins 2, 4, 5) squares the band-
             * passed signal with +-68 mV of hysteresis (R29 220 k / R30 1 k from its +-15 V output) and IC2 (pins 1, 6,
             * 7) turns it over; C4 / D3 and C3 / D2 (220 p) put the rising edge of either into TR2's base: two
             * triggers a cycle. TR2 empties C2 whenever one comes, and the CD4069s give 15 V until C2 has charged
             * again (MS20_FV_W): a trigger inside a pulse starts it over, so from 1 / (2 MS20_FV_W), 1.9 kHz, up the
             * pulses join and the output stays at the top. The signal crosses inside a sample, and each sample counts
             * the part of it the pulse covers. Then the 2-pole low-pass, IC3 (a TL081 follower) stopping at its rail. */
            k = 2.f;                                /* where in this sample a trigger came: 0 its start .. 1 its end */
            h = b - s->esp_b;
            if (!s->esp_pos && b > 0.068f) { s->esp_pos = 1; k = h > 0.f ? ms_clamp((0.068f - s->esp_b) / h, 0.f, 1.f) : 0.f; }
            else if (s->esp_pos && b < -0.068f) { s->esp_pos = 0; k = h < 0.f ? ms_clamp((-0.068f - s->esp_b) / h, 0.f, 1.f) : 0.f; }
            s->esp_b = b;
            if (k <= 1.f) { h = (s->esp_t < k ? s->esp_t : k) + 1.f - k; s->esp_t = MS20_FV_W - (1.f - k); }
            else { h = s->esp_t < 1.f ? s->esp_t : 1.f; s->esp_t = s->esp_t > 1.f ? s->esp_t - 1.f : 0.f; }
            s->sv[SRC_ESP_FV] = ms20_esp_fv(s->esp_fv, 15.f * h, espf) * esp_adj;   /* (ms20_esp_fv: IC3) */
        }

        /* The VCOs. TOTAL (J4: R72 100 k to ground, R71 10 k into IC6, a follower: x 1; with nothing in it, J3's tip,
         * the MG's triangle behind R144, 0.990 of it: ms20_nets) to the three MG / T.EXT knobs; FREQ (wired to EG1) to EG1 / EXT. VCO 1 + 2 CV IN is wired to the keyboard,
         * VCO 2 CV IN to VCO 1 + 2 CV IN: a plug there gives VCO 2 a voltage of its own. Below its offset (ms20_voff:
         * about 0 V) a VCO stops. */
        v_tb = MS_IN(DST_TOTAL, s->mg * (MG_R72 / (MG_R72 + MG_R144)));
        v_freq = MS_IN(DST_FREQ, e1v * k_freq);
        cv = MS_IN(DST_VCO_CV, s->cv);
        cv2 = MS_IN(DST_VCO2_CV, cv);
        f = ms_clamp(v_tb * a_fm_mg + v_freq * a_fm_eg, -12.f, 6.f);
        if (f != s->fm_x) { s->fm_x = f; s->fm_y = ms_exp2(f); }     /* (with both FM knobs at 0 it never changes) */
        fm = s->fm_y;
        f = (cv + voff1) * c1 * fm;
        inc1 = (uint32_t)ms_clamp(f, 256.f, 2.0e9f);   /* (256: standing still, and the steps' corrections stay finite) */
        f = (cv2 + voff2) * c2 * fm;
        inc2 = (uint32_t)ms_clamp(f, 256.f, 2.0e9f);
        ph1 += inc1;
        ph2 += inc2;
        if (sct && (sct == 1u ? ph1 < inc1 : ph2 < inc2)) {   /* the scope's trigger */
            s->scope_wrap[scwn & 7u] = scw;
            scwn++;
            s->scope_inc = sct == 1u ? inc1 : inc2;
        }
        /* VCO 1. The sawtooth is 7.5 V peak to peak (the block diagram's check point 10). The pulse is a comparator
         * on it (+-13.5 V through R2 100 k / R1 6.8 k: +-0.86 V); it also feeds the ring modulator whatever WAVE FORM says */
        sq1 = w1 == 2 || (w2 == 3 && !v2q) ? ms_pulse(ph1, inc1, pw) : 0.f;   /* (only those two use it) */
        if (w1 == 0) {                              /* the triangle: the rectifier, then R6 10 k / R7 100 k to +15 V */
            float a = (float)(int32_t)(ph1 - 0x80000000u) * (3.75f / 2147483648.f), q;
            uint32_t k;
            a = a < 0.f ? -a : a;
            q = a * (64.f / 3.84f);
            k = (uint32_t)q;
            q -= (float)k;
            o1 = 1.364f - 0.909f * (MS20_TRI[k] + (MS20_TRI[k + 1u] - MS20_TRI[k]) * q);
        } else if (w1 == 1) {
            o1 = ms_saw(ph1, inc1) * 3.75f;
        } else if (w1 == 2) {
            o1 = sq1 * 0.86f;
        } else {
            o1 = white;
        }
        /* VCO 2: sawtooth; square and a pulse of 14 % from one comparator (its threshold 0 V, or 2.7 V from R70 100 k /
         * R69 22 k); RING: a 4011 as an exclusive-or of VCO 1's pulse and VCO 2's square, 0 / 15 V through R65 47 k
         * onto R67 4.7 k with R68 100 k to -15 V: +0.69 / -0.62 V */
        if (v2q) { o2 = 0.f; v2i1 = inc1; v2i2 = inc2; }   /* (VCO 2 heard nowhere: see v2q) */
        else {
            if (w2 == 0) o2 = ms_saw(ph2, inc2) * 3.75f;
            else if (w2 == 1) o2 = ms_pulse(ph2, inc2, 0x80000000u) * 0.86f;
            else if (w2 == 2) o2 = ms_pulse(ph2, inc2, 0xDC560000u) * 0.86f;
            else o2 = 0.0385f - 0.6535f * sq1 * ms_pulse(ph2, inc2, 0x80000000u);
            s->sv[SRC_VCO2] = o2;
        }
        s->sv[SRC_VCO1] = o1;

        /* The mixer (IC8, inverting, 100 k all round; EXT SIGNAL IN is its third input), then R100 20 k / R104 47 down
         * to millivolts into the high-pass; its output through R108 2.2 k / R109 47 into the low-pass. The 33 uF after
         * each amplifier (C14, C32) takes the DC out. A little noise, as there is: it is what a filter starts singing from. */
        x = ms_clamp(-(o1 * lv1 + o2 * lv2 + MS_IN(DST_EXT_IN, 0.f)), -13.5f, 13.5f) + white * 2e-4f;
        /* (the cutoffs are worked out for every other sample, the high-pass's on one and the low-pass's on the next:
         * 44.1 kHz is fast enough for an oscillator patched into CUTOFF FREQ, and it is most of what a sample costs) */
        if (i & 1u) {
            f = hp_base + v_tb * a_hp_mg + MS_IN(DST_HP_CUT, e2f * k_vcf) * a_hp_eg;
            if (f != s->hp_f) {                     /* (a cutoff that stands still: as it was) */
                s->hp_f = f;
                s->hp_t = ms20_cut_t(f);
                s->hp_t2 = s->hp_t * (1.f / MS20_K35_R);
            }
        } else {
            f = lp_base + v_tb * a_lp_mg + MS_IN(DST_LP_CUT, e2f * k_vcf) * a_lp_eg;
            if (f != s->lp_f) {
                s->lp_f = f;
                s->lp_t = ms20_cut_t(f);
                s->lp_t2 = s->lp_t * (1.f / MS20_K35_R);
            }
        }
        y = ms20_k35(&s->hp, x * (47.f / 20047.f), s->hp_t, s->hp_t2, be_hp, 1, i == 0);
        s->hp_dc += (y - s->hp_dc) * 0.00019f;
        y -= s->hp_dc;
        if (sca == MS_SCOPE_HP) sc = y;
        if (scb == MS_SCOPE_HP) sc2 = y;
        y = ms20_k35(&s->lp, y * (47.f / 2247.f), s->lp_t, s->lp_t2, be_lp, 0, i == 0);
        s->lp_dc += (y - s->lp_dc) * 0.0001f;
        y -= s->lp_dc;
        if (sca && (uint16_t)++scn >= scd) {     /* the screen's scope */
            uint32_t w = scw & (MS_SCOPE_N - 1u);
            if (scz) ms20_dlazy(s, d11 | d14 << 1 | d1s << 2, vo1s, ~dpm & 7u);
            sc = sca == MS_SCOPE_LP ? y : sca == MS_SCOPE_MIX ? x : sca < MS_NSRC ? s->sv[sca] : sc;
            sc2 = scb == MS_SCOPE_LP ? y : scb == MS_SCOPE_MIX ? x : scb && scb < MS_NSRC ? s->sv[scb] : sc2;
            s->scope[0][w] = (int16_t)ms_clamp(sc * 1000.f, -32000.f, 32000.f);
            s->scope[1][w] = (int16_t)ms_clamp(sc2 * 1000.f, -32000.f, 32000.f);
            scw++;
            scn = 0;
        }

        /* The VCA (KLM-127): R123 6.2 k / R121 220 put 3.4 % of the low-pass's output, behind 212 ohms, on Q19's collector
         * (the emitter's arrow is on the lead to C35). Its emitter has R120 100 k to ground and C35 10 uF to IC11's virtual
         * ground (pin 6): R118 180 k with C34 100 p across it (8.8 kHz), then C33 1 uF into R119 1 k and VOLUME. Neither
         * end has a supply: the base current alone (EG2 through R125 and R124, and INITIAL GAIN's through D22 when it
         * conducts) makes it a conductance. Ebers-Moll, Ie the emitter's current, w its Vce over the rest point
         * -VT ln(1 + 1/bF) (where Ie is 0 and the base current leaves by the collector):
         *   Ie = bR Ib (1 - exp(-w / VT)) / (exp(-w / VT) + bR / (bF + 1))
         * w > 0, forward: exponential, up to (bF + 1) Ib; w < 0, reversed: no more than bR Ib (3.6 V out of IC11 at the peak
         * of EG2, 5.42 V). The collector's current, Ie - Ib, drops across R123 || R121; Ie splits between R120 and C35. At rest
         * (no signal) the emitter sits at (Rs Ib + VT ln(1 + 1/bF)) g R120 / (1 + g (Rs + R120)): 0.85 mV at SUSTAIN 10's top;
         * a change of Ib moves the collector by Rs dIb, which reaches IC11 until C35 has followed (18 ms at the top, the
         * transistor's 1/g + Rs || R120); with the VCA shut, C35 lets go through R120 alone (1 s). A Newton step a sample,
         * from the last w. */
        if (i & 1u) {                               /* R125, R122: EG2's Thevenin volts at R124's far end, 90.9 k behind;
                                                       D22's current (INITIAL GAIN) into it (worked out where it is read) */
            vx = s->e2 * (1e6f / 1.1e6f) + s->d22_i * VCA_RTH;
            if (vx != s->vca_vx) {                  /* (EG2 standing still, as at rest or at SUSTAIN: Ib as it was) */
                float vxc = ms_clamp(vx, 0.f, 10.2f);
                float t = vxc * (1.f / 0.02585f) + VCA_TR, vbe;
                s->vca_vx = vx;
                if (t < -16.f) {
                    vbe = vxc;
                    u = 0.f;
                } else {
                    float q = t < 32.f ? t * 2.f + 32.f : t * 0.25f + 88.f;
                    const float *c = MS20_LW + 4 * (int32_t)q;
                    float sq = q - (float)(int32_t)q;
                    vbe = 0.02585f * (c[0] + sq * (c[1] + sq * (c[2] + sq * c[3])) - VCA_LRHO);
                    u = (vxc - vbe) * (1.f / (VCA_RB + VCA_RTH));
                }
                s->vca_ib = u > 0.f ? u : 0.f;
                s->vca_vbe = vbe;
            }
        }
        {
            /* w = the collector (the source less R123 || R121 times Ie - Ib) less the emitter (C35's charge) less the
             * rest point (-VT ln(1 + 1/bF)): a0 + Rs (Ib - Ie) - w = 0, Newton for w's step: dw (1 + Rs Ie') = a0 +
             * Rs (Ib - Ie), Ie and its slope Ie' at the last w. With sn = e + bR / (bF + 1) (e = exp(-w / VT)), Ie = b / sn
             * and Ie' = g / sn^2 (b, g below), so dw = sn (a sn - Rs b) / q, a = a0 + Rs Ib, q = sn^2 + Rs g: one division,
             * h = 1 / (sn q), gives both 1 / sn (q h) and 1 / q (sn h). (sn under 1e12, w over -0.71 V: always, in the
             * circuit; past it sn q would overflow, and the two divisions are made) */
            const float kf = VCA_BR / (VCA_BF + 1.f);
            float ib = s->vca_ib, w = s->vca_w, a, ie = 0.f, dw;
            a = y * (220.f / 6420.f) - s->vca_c + VCA_RS * ib + 0.02585f * VCA_LN1BF - w;
            dw = a;
            if (ib >= 1e-15f) {                     /* (Ib under 1 fA, shut: Ie under 0.3 pA, 50 nV at IC11, not worked out) */
                float e = s->vca_e, sn, isn, b, gd, q, g;
                if (i == 0u || e < 0.f) e = ms_exp2(w * (-1.442695f / 0.02585f));
                sn = e + kf;
                b = VCA_BR * ib * (1.f - e);
                gd = VCA_BR * ib * (1.f + kf) * e * (1.f / 0.02585f);
                q = sn * sn + VCA_RS * gd;
                if (sn < 1e12f) {
                    float h = 1.f / (sn * q);
                    isn = q * h;
                    dw = (a * sn - VCA_RS * b) * (sn * sn * h);
                } else {
                    isn = 1.f / sn;
                    dw = sn * (a * sn - VCA_RS * b) / q;
                }
                ie = (b + gd * isn * dw) * isn;
                w += dw;
                g = dw * (-1.f / 0.02585f);
                if (g > 0.25f || g < -0.25f)
                    s->vca_e = ms_exp2(w * (-1.442695f / 0.02585f));
                else
                    s->vca_e = e * (1.f + g * (1.f + g * (0.5f + g * (1.f / 6.f + g * (1.f / 24.f + g * (1.f / 120.f))))));
            } else {
                w += dw;
                s->vca_e = -1.f;
            }
            s->vca_w = w;
            /* R120 takes Ve / 100 k of Ie to ground; the rest goes through C35 into IC11: Ie + Ie' dw */
            s->vca_i = ie - s->vca_c * (1.f / VCA_R120);
        }
        s->vca_c += s->vca_i * 1.134f;              /* C35 10 uF between the emitter and IC11's virtual ground */
        y = -180e3f * s->vca_i;
        s->out_lp += (y - s->out_lp) * 0.4674f;
        y = ms_clamp(s->out_lp, -13.5f, 13.5f) - s->out_dc;   /* IC11's output (at its rails), less C33's charge */
        s->sv[SRC_SIGNAL] = y * vol;                /* VOLUME's wiper, nothing else on it (MS_PH_R) */
        /* the wiper as it is: in its set of jacks (with the mixer's lead, unless something is in LINE OUT), what they
         * settle at now (not a sample late). C33 charges with what flows through R119 and the track above the wiper:
         * 14.5 Hz with nothing below it, 61 Hz at VOLUME 10 into the phones and a 10 k lead. The headphone amplifier
         * (R41 27 k / R42 4.7 k, inverting) hears the wiper */
        {
            uint32_t q, m = nets->onet[SRC_SIGNAL];
            float old_ph = s->sv[SRC_PHONES];
            wv = s->sv[SRC_SIGNAL];
            if (m < nets->n1) wv = nets->c[m] + nets->w1[m] * wv;
            else if (m != 255u) { wv = nets->c[m]; for (q = 1; q <= nets->nout[m]; q++) wv += nets->w[m][q] * s->sv[nets->out[m][q]]; }
            s->out_dc += (y - wv) * vol_k;
            s->sv[SRC_PHONES] = ms_clamp(wv * -5.74f, -13.5f, 13.5f);
            if (wlo_pq) wv += nets->w[m][wlo_pq] * (s->sv[SRC_PHONES] - old_ph);
        }

        /* two samples in, one out: the half-band filter over the last 23 (kept twice, so they lie in a row) */
        {
            uint32_t k = s->dec_i;
            float lo = s->sv[SRC_SIGNAL];
            if (nets->plug[DST_LINE_OUT]) {          /* the mixer's lead (in SIGNAL OUT when nothing is in LINE OUT): its jacks as they are now */
                uint32_t q, m = nets->net[DST_LINE_OUT];
                if (wlo) lo = wv;                   /* (SIGNAL OUT's set, as the wiper had it just now) */
                else {
                    lo = nets->c[m];
                    for (q = 1; q <= nets->nout[m]; q++) lo += nets->w[m][q] * s->sv[nets->out[m][q]];
                }
                /* the mixer's input: a capacitor (5 Hz: a CV patched in is no DC at the FM-1's output), its rails */
                s->line_dc += (lo - s->line_dc) * 0.000356f;
                lo = ms_clamp((lo - s->line_dc) * MS_LINE_GAIN, -13.5f, 13.5f);
            } else {
                s->line_dc = 0.f;
            }
            s->dec[k] = s->dec[k + 32u] = lo * (1.f / MS_VFS);
            s->dec_i = k = (k + 1u) & 31u;
            if (i & 1u) {
                const float *d = s->dec + k + 9u;   /* d[0] .. d[22]: the oldest .. the newest */
                out[i >> 1] = 0.5f * d[11] + HB[0] * (d[10] + d[12]) + HB[1] * (d[8] + d[14]) + HB[2] * (d[6] + d[16])
                            + HB[3] * (d[4] + d[18]) + HB[4] * (d[2] + d[20]) + HB[5] * (d[0] + d[22]);
                if (s->sync_rem) {
                    uint32_t fi = i >> 1;
                    if (fi < 32u) smask |= 1u << fi;
                    s->sync_rem--;
                }
            }
        }
    }
    s->sync_mask = smask;
    /* the panel's lamps (ms20_link.h): the MG's (LED1, lit by IC15b high: the triangle rising; see MG_C22), the
     * keyboard trigger's (LED2, lit by IC18 low: see KT_VSAT), the ESP's TRIG and PEAK */
    if (n) {                                        /* (for whoever looks: the sets as they were, the diode outputs not solved
                                                       with them: ms20_dlazy) */
        for (i = 0; i < nets->npl; i++) s->jv[nets->pl[i]] = s->nv[nets->net[nets->pl[i]]];
        if (dpm != 7u) ms20_dlazy(s, d11 | d14 << 1 | d1s << 2, vo1s, ~dpm & 7u);
    }
    s->lamp = (uint8_t)((s->mg_up ? 1u : 0u) | (s->kt18 < 0.f ? 2u : 0u) | (esp_on && s->esp_gate ? 4u : 0u) | (esp_on && s->esp_pk ? 8u : 0u));
    if (!(s->out_lp - s->out_lp == 0.f)) {         /* not a number, whatever made it: the signal path starts again */
        s->hp.s1 = s->hp.s2 = s->hp.x = s->hp.va = s->hp.vb = 0.f;   /* (field by field: a struct copy is a call to */
        s->lp.s1 = s->lp.s2 = s->lp.x = s->lp.va = s->lp.vb = 0.f;   /* memcpy, in XIP, out of the RAM render's reach) */
        s->hp.e = s->lp.e = s->vca_e = 1.f;
        s->hp_dc = s->lp_dc = s->vca_i = s->vca_c = s->vca_ib = s->vca_vbe = s->vca_w = s->d22_i = s->out_lp = s->out_dc = s->line_dc = s->pk = s->sh = s->mvca = 0.f;
        s->vca_vx = s->d22_a = -1e30f;
        ms20_esp_rest(s);
        for (i = 0; i < MS_NSRC; i++) s->sv[i] = 0.f;
        for (i = 0; i < 64u; i++) s->dec[i] = 0.f;
        s->v2q = v2q = 0;                           /* (VCO 2's output as the rest: 0 V) */
    }
    s->ph1 = ph1;
    s->ph2 = ph2;
    if (v2q) { s->v2i[0] = v2i1; s->v2i[1] = v2i2; s->v2i[2] = pw; s->v2w = (uint8_t)w2; }
    s->scope_n = (uint16_t)scn;
    s->scope_w = scw;
    s->scope_wn = scwn;
}

/* ms20_run with the player held as ctl has it, every frame alike (the tests, tools/render.c: a key, the wheel and the
 * switch move only between calls) */
static inline void ms20_render(ms20_t *s, const ms20_patch_t *pt, const ms20_ctl_t *ctl, float *out, uint32_t n)
{
    uint32_t fr[256], i, k, w = ms20_frame(ctl->note, ctl->gate, ctl->wheel, ctl->button);
    fr[0] = w;
    do {
        k = n > 256u ? 256u : n;
        for (i = 0; i < k; i++) fr[i] = w;
        ms20_run(s, pt, fr, out, k);
        out += k;
        n -= k;
    } while (n);
}
#endif
