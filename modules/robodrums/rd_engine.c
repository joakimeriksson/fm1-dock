/* SPDX-License-Identifier: GPL-3.0-only */
/* The ROBODRUMS engine (rd_engine.h). */
#include "rd_engine.h"

#ifndef RD_HOT
#define RD_HOT
#endif

/* each voice's ranges: its pitch (Hz), its decay (ms), how far it bends down from (semitones at tone 100),
 * its noise filter (Hz) and where it sits (left 0 .. right 100) */
typedef struct { uint16_t f_lo, f_hi, d_lo, d_hi; uint8_t bend, noise, pan, kind; uint16_t nf_lo, nf_hi; } rd_spec_t;
enum { K_TONE, K_SNARE, K_TSCHAK, K_HAT };
static const rd_spec_t SPEC[RD_VOICES] = {
    /*   f_lo  f_hi  d_lo  d_hi bend noise pan kind      nf_lo  nf_hi */
    {     40,   90,   80,  900,  30,   0,  50, K_TONE,       0,     0 },   /* KICK */
    {    150,  280,   60,  450,   5,  70,  50, K_SNARE,   1800,  5000 },   /* SNARE */
    {      0,    0,   50,  400,   0, 100,  45, K_TSCHAK,   900,  4500 },   /* TSCHAK */
    {      0,    0,   15,  150,   0, 100,  62, K_HAT,     5000, 11000 },   /* HAT closed */
    {      0,    0,  120, 1200,   0, 100,  62, K_HAT,     5000, 11000 },   /* HAT open */
    {     70,  180,  100,  700,   7,   5,  35, K_TONE,       0,     0 },   /* TOM low */
    {    130,  330,   80,  600,   7,   5,  65, K_TONE,       0,     0 },   /* TOM high */
    {   1500, 3500,   10,   90,   0,  10,  30, K_TONE,       0,     0 },   /* CLAVE (Hi-Q) */
    {    400, 1300,   15,  150,   2,  10,  70, K_TONE,       0,     0 },   /* WOOD */
};

void rd_init(rd_t *d)
{
    uint32_t i, *w = (uint32_t *)d;
    for (i = 0; i < sizeof *d / 4; i++) w[i] = 0;
    d->ch_vol = Q16;
    d->seed = 0x2F6E2B1Du;
    d->pat.len = 16;
    d->pat.tempo = 115;
    d->sps_q8 = 44100u * 60u * 256u / (115u * 4u);
}
void rd_set_kit(rd_t *d, const rd_kit_t *k) { if (k != &d->kit) d->kit = *k; }
void rd_set_pat(rd_t *d, const rd_pat_t *p)
{
    uint32_t bpm;
    if (p != &d->pat) d->pat = *p;
    bpm = d->pat.tempo < 40u ? 40u : d->pat.tempo > 240u ? 240u : d->pat.tempo;
    d->sps_q8 = 44100u * 60u * 256u / (bpm * 4u);
}
void rd_hit(rd_t *d, uint32_t voice, uint32_t vel)
{
    if (voice >= RD_VOICES) return;
    d->trig_vel[voice] = (uint8_t)(vel > 127u ? 127u : vel);
    d->trig_req[voice]++;
}
void rd_run(rd_t *d, uint32_t on) { d->run_on = (uint8_t)(on != 0); d->run_from = 0; d->run_req++; }
void rd_midi_rt(rd_t *d, uint32_t st)
{
    if (st == 0xF8u) kk_xclk_clock(&d->x);
    else if (st == 0xFAu || st == 0xFBu) {
        kk_xclk_start(&d->x);
        d->run_on = 1; d->run_from = st == 0xFAu ? 1u : 2u; d->run_req++;
    } else if (st == 0xFCu) rd_run(d, 0);
}
int rd_position(const rd_t *d)
{
    uint32_t len = d->pat.len ? d->pat.len : 16u;
    return d->running ? (int)((d->pos + len - 1u) % len) : -1;
}

/* a value 0..100 across lo..hi, exponentially (pitch, time) */
static int32_t expo(uint32_t lo, uint32_t hi, uint32_t v)
{
    /* lo (hi / lo)^(v / 100): in notes, lo 2^(12 log2(hi / lo) v / 1200 ... ) by the exp2 table: log2 by a loop */
    uint32_t r = lo, k;
    int32_t oct_q16 = 0;
    if (!lo || hi <= lo) return (int32_t)lo;
    for (k = 0; k < 16u && (r << 1) <= hi; k++) { r <<= 1; oct_q16 += Q16; }
    oct_q16 += (int32_t)(((hi - r) << 16) / r);  /* + the rest, as a straight line (near enough a log) */
    return KK_MUL((int32_t)lo << 8, kk_exp2(KK_MUL(oct_q16, (int32_t)v * 655, 16)), 16) >> 8;
}

KK_IN void strike(rd_t *d, uint32_t i, uint32_t vel)
{
    const rd_spec_t *s = &SPEC[i];
    const rd_vpar_t *p = &d->kit.v[i];
    rd_voice_t *v = &d->vo[i];
    int32_t a = (int32_t)vel * (Q30 / 127), ms = expo(s->d_lo, s->d_hi, p->decay);
    v->amp = s->kind == K_TONE || s->kind == K_SNARE ? a : 0;
    v->k_amp = Q30 - kk_k_of_ms((s->kind == K_SNARE ? ms * 3 / 5 : ms) * Q16 / 3);   /* (to -26 dB in the time) */
    v->namp = 0;
    v->sweep = 0;
    if (s->noise) {
        int32_t mix = s->kind == K_SNARE ? 20 + (int32_t)p->tone * 7 / 10 : s->noise;   /* the snare's TONE: its noise */
        v->namp = v->nlev = KK_MUL(a, mix * 655, 16);
        v->k_namp = Q30 - kk_k_of_ms(ms * Q16 / 3);
        if (s->kind == K_TONE) v->k_namp = Q30 - kk_k_of_ms(4 * Q16);   /* a breath of noise in the strike */
    }
    if (s->kind == K_TONE || s->kind == K_SNARE) {
        int32_t hz = expo(s->f_lo, s->f_hi, p->tune), bend = (int32_t)s->bend * (int32_t)p->tone * (Q16 / 100);
        v->inc0 = kk_inc(hz * Q16);
        if (s->kind == K_SNARE) bend = 3 * Q16;
        /* the bend: the pitch starts bend semitones up and falls in ~20 ms */
        v->bend = (int32_t)(kk_inc(KK_MUL(hz * Q16, kk_exp2(bend / 12), 16)) - v->inc0);
        v->k_bend = Q30 - kk_k_of_ms(8 * Q16);
        v->ph = 0;
        v->click = i == RD_KICK ? KK_MUL(a >> 10, (int32_t)p->tone * 400, 16) : 0;
    } else {
        int32_t nf = expo(s->nf_lo, s->nf_hi, p->tune);
        v->ff = (int32_t)(((int64_t)(nf * Q16) * 76491) >> 16);
        if (v->ff > (int32_t)(Q30 * 0.9)) v->ff = (int32_t)(Q30 * 0.9);
        /* TONE: the TSCHAK's and the hats' resonance */
        v->fd = s->kind == K_TSCHAK ? Q16 * 3 / 2 - (int32_t)p->tone * 850 : Q16 - (int32_t)p->tone * 450;
        v->nb = s->kind == K_TSCHAK ? 2 : 0;    /* the TSCHAK: two more bursts, 11 ms apart (a hand clap's) */
        v->bursts = 485;
    }
    if (s->kind == K_SNARE) {
        int32_t nf = expo(s->nf_lo, s->nf_hi, 50);
        v->ff = (int32_t)(((int64_t)(nf * Q16) * 76491) >> 16);
        v->fd = Q16 * 6 / 5;
    }
    /* CC 85 selects the swept kit articulation without changing the saved kit.
     * The kick and snare share a short falling body. The snare adds a
     * moving band of noise, and the closed hat sits behind the attack. */
    if (d->sweep_mode && (i == RD_KICK || i == RD_SNARE)) {
        v->inc0 = kk_inc(84 * Q16);
        v->bend = (int32_t)kk_inc(225 * Q16);
        v->k_bend = Q30 - kk_k_of_ms(22 * Q16);
        v->k_amp = Q30 - kk_k_of_ms(35 * Q16);
        v->amp = KK_MUL(a, i == RD_KICK ? 40500 : 41600, 16);
        v->click = 0;
        if (i == RD_SNARE) {
            v->ff = 1120 * 76491;
            v->sweep = 5350 * 76491;
            v->sweep_k = Q30 - kk_k_of_ms(26 * Q16);
            v->fd = Q16 * 2 / 5;
            v->namp = a;
            v->k_namp = Q30 - kk_k_of_ms(49 * Q16);
        }
    } else if (d->sweep_mode && i == RD_HATC) {
        v->namp >>= 1;
        v->k_namp = Q30 - kk_k_of_ms(9 * Q16);
    }
    v->active = 1;
}

RD_HOT void rd_render(rd_t *d, int32_t *out, uint32_t n)
{
    uint32_t i, k;
    int32_t gl[RD_VOICES], gr[RD_VOICES], vol = KK_MUL((int32_t)d->kit.volume * 655, d->ch_vol, 16);
    uint32_t len = d->pat.len ? (d->pat.len > RD_STEPS ? RD_STEPS : d->pat.len) : 16u;
    /* the strikes the main loop asked for, the run or stop */
    for (k = 0; k < RD_VOICES; k++)
        if (d->trig_req[k] != d->trig_done[k]) { d->trig_done[k] = d->trig_req[k]; strike(d, k, d->trig_vel[k]); }
    if (d->run_req != d->run_done) {
        d->run_done = d->run_req;
        if (d->run_on && d->run_from == 2u && !d->running) { d->running = 1; d->counter_q8 = 0; }
        else if (d->run_on && (!d->running || d->run_from == 1u)) { d->running = 1; d->pos = 0; d->counter_q8 = 0; d->steps = 0; }
        else if (!d->run_on) d->running = 0;
    }
    for (k = 0; k < RD_VOICES; k++) {           /* where each sits, and its level */
        int32_t lv = (int32_t)d->kit.v[k].level * 655, pan = (int32_t)SPEC[k].pan * 655;
        gl[k] = KK_MUL(lv, Q16 - (pan >> 1), 16);
        gr[k] = KK_MUL(lv, Q16 / 2 + (pan >> 1), 16);
    }
    for (i = 0; i < n; i++) {
        int32_t l = 0, r = 0, nz;
        kk_xclk_sample(&d->x);
        if (d->running) {
            if (d->x.active ? kk_xclk_due(&d->x, d->pos >= len ? 0u : d->pos, d->pat.swing) : d->counter_q8 <= 0) {
                if (d->pos >= len) d->pos = 0;
                for (k = 0; k < RD_VOICES; k++)
                    if ((d->pat.on[k] >> d->pos & 1u) && !(d->mute >> k & 1u))
                        strike(d, k, d->pat.acc[k] >> d->pos & 1u ? 127u : 127u - (uint32_t)d->kit.accent * 60u / 100u);
                if (d->x.active) d->counter_q8 = (int32_t)d->sps_q8;   /* (should the clock stop: one step on) */
                else d->counter_q8 += (int32_t)d->sps_q8 + ((d->pos & 1u) ? -1 : 1) * (int32_t)((d->sps_q8 / 300u) * d->pat.swing);
                d->pos++;
                d->steps++;
            }
            if (!d->x.active) d->counter_q8 -= 256;
        }
        nz = kk_noise(&d->seed);
        for (k = 0; k < RD_VOICES; k++) {
            rd_voice_t *v = &d->vo[k];
            int32_t s = 0;
            if (!v->active) continue;
            if (v->amp) {
                s = KK_MUL(kk_sin(v->ph), v->amp, 30);
                v->ph += v->inc0 + (uint32_t)v->bend;
                v->bend = KK_MUL(v->bend, v->k_bend, 30);
                v->amp = KK_MUL(v->amp, v->k_amp, 30);
                if (v->amp < 4096) v->amp = 0;
                if (v->click) { s += v->click; v->click = KK_MUL(v->click, 1006632960, 30); if (v->click < 64 && v->click > -64) v->click = 0; }
            }
            if (v->namp) {
                int32_t x = KK_MUL(nz, v->namp, 30), y;
                if (v->sweep) v->sweep = KK_MUL(v->sweep, v->sweep_k, 30);
                kk_svf_run(&v->f, x, v->ff + v->sweep, v->fd);
                y = SPEC[k].kind == K_HAT ? x - v->f.lp - KK_MUL(v->f.bp, v->fd, 16)   /* the highpass */
                  : KK_MUL(v->f.bp, v->fd, 16) * 2;
                if (SPEC[k].kind == K_TONE) y = KK_MUL(y, Q16 / 4, 16);
                s += y;
                v->namp = KK_MUL(v->namp, v->k_namp, 30);
                if (v->nb && --v->bursts == 0) {   /* the TSCHAK's next burst */
                    v->namp = v->nlev;
                    v->nb--;
                    v->bursts = 485;
                }
                if (v->namp < 4096) v->namp = 0;
            }
            if (!v->amp && !v->namp) v->active = 0;
            l += KK_MUL(s, gl[k], 16);
            r += KK_MUL(s, gr[k], 16);
        }
        l = kk_out(KK_MUL(l, vol, 16));
        r = kk_out(KK_MUL(r, vol, 16));
        out[2 * i] += l;
        out[2 * i + 1] += r;
    }
}
