/* SPDX-License-Identifier: GPL-3.0-only */
/* The Polymoog engine (pm_engine.h). The voices run in steps of 32 samples: the vibrato, the pitch and the
 * filter's tuning once a step, the oscillators, the filters and the contours every sample. */
#include "pm_engine.h"

#ifndef PM_HOT
#define PM_HOT
#endif
#define STEP 32u

void pm_init(pm_t *m)
{
    uint32_t i, *w = (uint32_t *)m;
    for (i = 0; i < sizeof *m / 4; i++) w[i] = 0;
    m->ch_vol = Q16;
    m->eph[1] = 0x55555555u;                    /* the ensemble's three taps a third of a turn apart */
    m->eph[2] = 0xAAAAAAAAu;
}

/* a 0..100 knob over 100 Hz .. 6 kHz (G2 + 71 semitones), as an SVF coefficient (run twice a sample) */
static int32_t res_coef(uint32_t r)
{
    int32_t hz = kk_hz(43 * Q16 + (int32_t)r * (71 * Q16 / 100));
    return (int32_t)(((int64_t)hz * 76491) >> 16);
}
void pm_set_patch(pm_t *m, const pm_patch_t *p)
{
    uint32_t i;
    if (p != &m->patch) m->patch = *p;
    p = &m->patch;
    for (i = 0; i < PM_VOICES; i++) {
        kk_env_set(&m->v[i].ae, p->a, p->d, p->s, p->r);
        kk_env_set(&m->v[i].fe, p->fa, p->fd, p->fs, p->fr);
    }
    m->lfo_inc = kk_inc(Q16 / 2 + (int32_t)p->vib_rate * 5243) * STEP;   /* 0.5 .. 8.5 Hz, a step at a time */
    m->einc = kk_inc(Q16 / 10 + (int32_t)p->ens_rate * 983);              /* 0.1 .. 1.6 Hz */
    m->res_f[0] = res_coef(p->r1);
    m->res_f[1] = res_coef(p->r2);
    m->res_f[2] = res_coef(p->r3);
}

void pm_note(pm_t *m, uint32_t note, uint32_t vel)
{
    uint32_t k = m->req_n;
    if (note > 127u) return;
    m->req[k & 15u].note = (uint8_t)note;
    m->req[k & 15u].vel = (uint8_t)(vel > 127u ? 127u : vel);
    m->req_n = k + 1u;                          /* (the event before the count: one writer, a word stored last) */
}
void pm_all_off(pm_t *m)
{
    uint32_t i;
    for (i = 0; i < PM_VOICES; i++) { m->v[i].gate = 0; kk_env_gate(&m->v[i].ae, 0); kk_env_gate(&m->v[i].fe, 0); }
}

KK_IN void take_note(pm_t *m, uint32_t note, uint32_t vel)
{
    uint32_t i, pick = 0, best = 0xFFFFFFFFu;
    if (!vel) {
        for (i = 0; i < PM_VOICES; i++)
            if (m->v[i].note == note && m->v[i].gate) { m->v[i].gate = 0; kk_env_gate(&m->v[i].ae, 0); kk_env_gate(&m->v[i].fe, 0); }
        return;
    }
    for (i = 0; i < PM_VOICES; i++) {           /* the same key again, a silent voice, the quietest released one, else the oldest */
        pm_voice_t *v = &m->v[i];
        uint32_t sc = v->note == note && v->ae.stage ? 0u : !v->ae.stage ? 1u
                    : !v->gate ? 2u + (uint32_t)(v->ae.level >> 12)
                    : 0x7FFFFFFFu - (m->ages - v->age);
        if (sc < best) { best = sc; pick = i; }
    }
    {
        pm_voice_t *v = &m->v[pick];
        int32_t vs = (int32_t)m->patch.vel;     /* velocity: none .. all of the level */
        v->note = (uint8_t)note;
        v->gate = 1;
        v->age = ++m->ages;
        v->vel = Q16 - KK_MUL(vs * 655, Q16 - (int32_t)vel * 516, 16);   /* 516 = 65536 / 127 */
        if (!v->ae.stage) { v->ph1 = v->age * 2654435761u; v->ph2 = v->ph1 * 7u + 0x9E3779B9u; }   /* (free-running banks: any phase) */
        kk_env_gate(&v->ae, 1);
        kk_env_gate(&v->fe, 1);
    }
}

void pm_set_echo(pm_t *m, uint32_t mix, uint32_t fb, uint32_t ms)
{
    uint32_t d = ms * (KK_SR / 4000u);          /* (the line runs at a quarter of the rate) */
    m->e_d = d < 64u ? 64u : d > PM_ECHO - 1u ? PM_ECHO - 1u : d;
    m->e_mix = (int32_t)(mix > 100u ? 100u : mix) * 655;
    m->e_fb = (int32_t)(fb > 90u ? 90u : fb) * 655;
}
PM_HOT void pm_render(pm_t *m, int32_t *out, uint32_t n)
{
    const pm_patch_t *p = &m->patch;
    uint32_t i, j, k;
    uint32_t fixed_carrier = p->wave2 == PM_RING_FIXED ? kk_inc_note((int32_t)p->detune * Q16) : 0;
    int32_t pw = (int32_t)(p->pw < 5u ? 5u : p->pw > 50u ? 50u : p->pw) * 655, det = p->wave2 == PM_RING ? (int32_t)p->detune * (Q16 / 4) : (int32_t)p->detune * 16;   /* up to 25 cents (RING: semitones) */
    int32_t damp = 2 * Q16 - (int32_t)p->reso * 1220, env_amt = (int32_t)p->env_amt * (72 * Q16 / 100);
    int32_t cut = 30 * Q16 + (int32_t)p->cutoff * (96 * Q16 / 100), kbd = (int32_t)p->kbd * 655;
    int32_t vib = (int32_t)p->vib_depth * 40, oct = ((int32_t)p->oct - 1) * 12 * Q16;
    int32_t res_amt = (int32_t)p->res_amt * 655, ens_depth = (int32_t)p->ens_depth * 86507, mix = (int32_t)p->ens_mix * 655;
    int32_t vol = KK_MUL((int32_t)p->volume * 655, m->ch_vol, 16);
    uint32_t pwq = (uint32_t)pw << 16;
    /* the pulse's own DC (-0.8 at a 10 % width) taken out: a note's start and end are no thump in the bass */
    int32_t pdc = (int32_t)(pwq >> 11) - Q20;
    while (m->done_n != m->req_n) {             /* the keys since the last block */
        k = m->done_n & 15u;
        take_note(m, m->req[k].note, m->req[k].vel);
        m->done_n++;
    }
    for (i = 0; i < n; i += STEP) {
        uint32_t len = n - i < STEP ? n - i : STEP;
        int32_t lfo = kk_sin(m->lfo_ph), buf[STEP];
        m->lfo_ph += m->lfo_inc;
        for (j = 0; j < len; j++) buf[j] = 0;
        for (k = 0; k < PM_VOICES; k++) {
            pm_voice_t *v = &m->v[k];
            int32_t nq, fq, cn;
            uint32_t flutter;
            if (!v->ae.stage) continue;
            nq = (int32_t)v->note * Q16 + oct + KK_MUL(lfo, vib, 20);
            flutter = fixed_carrier && nq < 12 * Q16;
            /* The sub-audio mode uses a slightly brighter centre frequency. */
            v->inc1 = flutter ? fixed_carrier + (fixed_carrier >> 5) : fixed_carrier ? fixed_carrier : kk_inc_note(nq);
            v->inc2 = kk_inc_note(fixed_carrier ? nq : nq + det);
            cn = cut + KK_MUL(nq - 60 * Q16, kbd, 16) + KK_MUL(v->fe.level >> 14, env_amt, 16)
               + KK_MUL(Q16 - v->vel, -12 * Q16, 16);   /* a softer key, a darker note */
            /* (~11.2 kHz at most, f 0.80: run twice, the SVF is stable while f * f + 2 f damp < 4, which at RESON 0,
             * damp 2, is f < 0.83; at 12.5 kHz, as before, CUTOFF 100 with little RESON blew up) */
            cn = cn > 125 * Q16 ? 125 * Q16 : cn;
            fq = (int32_t)(((int64_t)kk_hz(cn) * 76491) >> 16);
            for (j = 0; j < len; j++) {
                int32_t o1, o2, a;
                o1 = p->wave1 == PM_SAW ? kk_saw(v->ph1, v->inc1) : p->wave1 == PM_PULSE ? kk_pulse(v->ph1, v->inc1, pwq) - pdc : 0;
                if (p->wave2 == PM_RING || fixed_carrier) {
                    int32_t mod = kk_sin(v->ph2);
                    if (flutter) {             /* sub-audio modulation: short pulses at the sine's positive and negative peaks */
                        int32_t power = KK_MUL(mod, mod, 20);
                        power = KK_MUL(power, power, 20);
                        power = KK_MUL(power, power, 20);
                        power = KK_MUL(power, power, 20);
                        /* Split each burst into two lobes. The twelfth harmonic
                         * stays phase locked to the pulse envelope. */
                        mod = KK_MUL(kk_sin(v->ph2 * 12u), power, 20);
                    }
                    o2 = KK_MUL(o1, mod, 20);
                } else {
                    o2 = p->wave2 == PM_SAW ? kk_saw(v->ph2, v->inc2)
                       : p->wave2 == PM_PULSE ? kk_pulse(v->ph2, v->inc2, pwq) - pdc : 0;
                }
                v->ph1 += v->inc1;
                v->ph2 += v->inc2;
                kk_svf_run(&v->f, (fixed_carrier ? o2 : o1 + o2) >> 1, fq, damp);
                kk_env_run(&v->fe);
                a = kk_env_run(&v->ae);
                buf[j] += KK_MUL(KK_MUL(v->f.lp, a >> 10, 20), v->vel, 16);
            }
        }
        for (j = 0; j < len; j++) {
            int32_t x = buf[j] / 3, y, l, r, t[3], q;   /* (six voices: a third each keeps a chord in) */
            uint32_t e;
            /* the resonators: three peaks beside the dry */
            if (res_amt) {
                int32_t rs = 0;
                for (q = 0; q < 3; q++) { kk_svf_run(&m->res[q], x, m->res_f[q], Q16 / 3); rs += KK_MUL(m->res[q].bp, Q16 / 3, 16); }
                x += KK_MUL(rs, res_amt, 16);
            }
            /* the ensemble: three taps on a line, each swaying about 10 ms, a third of a turn apart */
            m->line[m->wpos & (PM_DELAY - 1u)] = (int16_t)(x > 32767 * 32 ? 32767 : x < -32767 * 32 ? -32767 : x / 32);
            for (e = 0; e < 3u; e++) {
                int32_t d = (441 << 16) + KK_MUL(kk_sin(m->eph[e]), ens_depth, 20);   /* 10 ms, +- up to 3 ms: samples Q16 */
                uint32_t di = (uint32_t)d >> 16, fr = (uint32_t)d & 0xFFFFu, rp = m->wpos - di;
                int32_t s0 = m->line[rp & (PM_DELAY - 1u)], s1 = m->line[(rp - 1u) & (PM_DELAY - 1u)];
                t[e] = (s0 + (int32_t)(((int64_t)(s1 - s0) * fr) >> 16)) * 32;
                m->eph[e] += m->einc;
            }
            m->wpos++;
            y = KK_MUL(x, Q16 - (mix >> 1), 16);
            l = y + KK_MUL((t[0] + t[1]) >> 1, mix, 16);
            r = y + KK_MUL((t[1] + t[2]) >> 1, mix, 16);
            if (m->e_mix) {                     /* the echo, a tape's: at a quarter of the rate (cheap, and darker),
                                                 * each repeat darker still; left the time, right half of it */
                m->e_acc += x;
                if (++m->esub == 4u) {
                    int32_t a = m->echo[(m->epos - m->e_d) & (PM_ECHO - 1u)] * 32;
                    int32_t b = m->echo[(m->epos - (m->e_d >> 1)) & (PM_ECHO - 1u)] * 32, w;
                    m->e_lp += KK_MUL(a - m->e_lp, 30000, 16);
                    w = (m->e_acc >> 2) + KK_MUL(m->e_lp, m->e_fb, 16);
                    m->echo[m->epos & (PM_ECHO - 1u)] = (int16_t)(w > 32767 * 32 ? 32767 : w < -32767 * 32 ? -32767 : w / 32);
                    m->epos++;
                    m->esub = 0;
                    m->e_acc = 0;
                    m->e_tl = KK_MUL(m->e_lp, m->e_mix, 16);
                    m->e_tr = KK_MUL(b, m->e_mix, 16) >> 1;
                }
                m->e_l += (m->e_tl - m->e_l) >> 2;
                m->e_r += (m->e_tr - m->e_r) >> 2;
                l += m->e_l;
                r += m->e_r;
            }
            l = kk_out(kk_dc_run(&m->dcl, KK_MUL(l, vol, 16)));
            r = kk_out(kk_dc_run(&m->dcr, KK_MUL(r, vol, 16)));
            out[2 * (i + j)] += l;
            out[2 * (i + j) + 1] += r;
        }
    }
}
