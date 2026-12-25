/* SPDX-License-Identifier: GPL-3.0-only */
/* The Minimoog engine (mm_engine.h). */
#include "mm_engine.h"

#ifndef MM_HOT
#define MM_HOT
#endif

void mm_init(mm_t *m)
{
    uint32_t i, *w = (uint32_t *)m;
    for (i = 0; i < sizeof *m / 4; i++) w[i] = 0;
    m->ch_vol = Q16;
    m->seed = 0x7A3B19C5u;
    m->note_q16 = m->target_q16 = 48 * Q16;
    m->wheel_live = -1;
    m->seq.len = 16;
    m->seq.tempo = 115;
    kk_seq_tempo(&m->clk, 115);
}

void mm_set_patch(mm_t *m, const mm_patch_t *p)
{
    m->cutoff_offset = 0;
    if (p != &m->patch) m->patch = *p;
    p = &m->patch;
    /* the contours: the DECAY switch on, the release is the decay; off, a short 8 ms */
    kk_env_set(&m->fenv, p->fa, p->fd, p->fs, p->f_rel ? p->fd : 14u);
    kk_env_set(&m->lenv, p->la, p->ld, p->ls, p->l_rel ? p->ld : 14u);
    m->glide_k = p->glide ? kk_k_of_ms(kk_ms_of(p->glide * 85u / 100u) * 2 / 3) : Q30;   /* to ~3 s */
    m->k_res = (int32_t)p->emphasis * 2720;     /* 0 .. 4.15: oscillates near the top */
}
void mm_set_echo(mm_t *m, uint32_t mix, uint32_t fb, uint32_t ms)
{
    uint32_t d = ms * (KK_SR / 4000u);          /* (the line runs at a quarter of the rate) */
    m->e_d = d < 64u ? 64u : d > MM_ECHO - 1u ? MM_ECHO - 1u : d;
    m->e_mix = (int32_t)(mix > 100u ? 100u : mix) * 655;
    m->e_fb = (int32_t)(fb > 90u ? 90u : fb) * 655;
}
void mm_set_seq(mm_t *m, const kk_seq_t *s)
{
    if (s != &m->seq) m->seq = *s;
    kk_seq_tempo(&m->clk, m->seq.tempo);
}
void mm_run(mm_t *m, uint32_t on) { kk_seq_run(&m->clk, on); }

KK_IN void voice_on(mm_t *m, uint32_t note, uint32_t accent, uint32_t retrig)
{
    m->target_q16 = (int32_t)note * Q16;
    if (!m->patch.glide) m->note_q16 = m->target_q16;
    if (retrig || !m->gate) { kk_env_gate(&m->fenv, 1); kk_env_gate(&m->lenv, 1); }
    m->accent_q16 = accent ? (int32_t)m->patch.accent * 655 : 0;
    m->gate = 1;
}
KK_IN void voice_off(mm_t *m)
{
    m->gate = 0;
    kk_env_gate(&m->fenv, 0);
    kk_env_gate(&m->lenv, 0);
}
void mm_note_on(mm_t *m, uint32_t note, uint32_t vel)
{
    uint32_t i;
    (void)vel;                                  /* (a Minimoog has no velocity) */
    if (note > 127u) return;
    if (m->clk.running) { m->clk.transpose = (int8_t)((int32_t)note - 48); return; }
    for (i = 0; i < m->n_held; i++) if (m->held[i] == note) break;
    if (i == m->n_held) {
        if (m->n_held == 16u) { for (i = 1; i < 16u; i++) m->held[i - 1] = m->held[i]; m->n_held = 15; }
        m->held[m->n_held++] = (uint8_t)note;
    }
    /* single trigger, as the instrument: a key over a held one glides there without a new attack */
    voice_on(m, note, 0, m->n_held == 1u);
}
void mm_note_off(mm_t *m, uint32_t note)
{
    uint32_t i, j;
    for (i = 0; i < m->n_held; i++)
        if (m->held[i] == note) {
            for (j = i + 1; j < m->n_held; j++) m->held[j - 1] = m->held[j];
            m->n_held--;
            break;
        }
    if (m->clk.running) return;
    if (m->n_held) voice_on(m, m->held[m->n_held - 1], 0, 0);   /* back to the last key still down, legato */
    else voice_off(m);
}
void mm_all_off(mm_t *m) { m->n_held = 0; voice_off(m); }
void mm_bend(mm_t *m, int32_t v14) { m->bend_q16 = (int32_t)(((int64_t)(v14 - 8192) * m->patch.bend * Q16) >> 13); }

/* one oscillator's wave, Q20; OSC 3's second wave is the reversed saw */
KK_IN int32_t wave(uint32_t ph, uint32_t inc, uint32_t w, uint32_t third)
{
    switch (w) {
    case MM_TRI: return kk_tri(ph);
    case MM_SHARK:
        if (third) return -kk_saw(ph, inc);
        return (kk_tri(ph) >> 1) + (kk_saw(ph, inc) >> 1);   /* the "sharktooth": half way from triangle to saw */
    case MM_SAW: return kk_saw(ph, inc);
    case MM_SQUARE: return kk_pulse(ph, inc, 0x80000000u);
    case MM_WIDE: return kk_pulse(ph, inc, 0x50000000u);    /* ~31 % */
    default: return kk_pulse(ph, inc, 0x1C000000u);         /* ~11 % */
    }
}
/* a range to an offset in notes Q16: LO six octaves under 8' (OSC 3 off the keys: 4 Hz, 2.7 .. 6 Hz by TUNE). (-60 notes
 * would be 0xFFC40000, an address in the chip ROM's range: the build refuses such a constant) */
KK_IN int32_t range_q16(uint32_t r) { return r == MM_LO ? -72 * Q16 : ((int32_t)r - 3) * 12 * Q16; }

MM_HOT void mm_render(mm_t *m, int32_t *out, uint32_t n)
{
    const mm_patch_t *p = &m->patch;
    uint32_t i;
    int32_t cut_base, kbd, contour, l1, l2, l3, ln, lr, vol, loop, wheel, mod_pitch, mod_filt, mix_n, off2, off3, off1;
    int32_t feedback = m->k_res;
    const int filter_only = p->emphasis == 100 && !(p->o1_lvl | p->o2_lvl | p->o3_lvl | p->ring);
    if (kk_seq_block(&m->clk)) voice_off(m);
    /* the block's constants */
    cut_base = 20 * Q16 + (int32_t)p->cutoff * (110 * Q16 / 100);            /* notes 20 .. 130 */
    kbd = (int32_t)p->kbd * (Q16 / 3);                                       /* 0, 1/3, 2/3, 1 */
    contour = (int32_t)p->contour * (72 * Q16 / 100);                        /* up to six octaves */
    l1 = (int32_t)p->o1_lvl * 655; l2 = (int32_t)p->o2_lvl * 655; l3 = (int32_t)p->o3_lvl * 655;
    ln = (int32_t)p->noise * 655;
    lr = (int32_t)p->ring * 1310;                                            /* (the product is quieter: twice) */
    loop = (int32_t)p->loop * 655;
    vol = KK_MUL((int32_t)p->volume * 1180, m->ch_vol, 16);
    wheel = m->wheel_live >= 0 ? m->wheel_live : (int32_t)p->wheel * 655;    /* Q16 */
    mod_pitch = p->mod_osc ? KK_MUL(wheel, 4 * Q16, 16) : 0;                /* up to four semitones */
    mod_filt = p->mod_filt ? KK_MUL(wheel, 36 * Q16, 16) : 0;               /* up to three */
    mix_n = (int32_t)p->mod_mix * 655;
    off1 = range_q16(p->o1_range);
    off2 = range_q16(p->o2_range) + ((int32_t)p->o2_tune - 7) * Q16 + ((int32_t)p->o2_fine - 50) * 655;
    off3 = range_q16(p->o3_range) + ((int32_t)p->o3_tune - 7) * Q16;

    for (i = 0; i < n; i++) {
        int32_t fe, le, o1, o2, o3, nz, mod, mix, x, y, s, base;
        uint32_t ev = kk_seq_tick(&m->clk, &m->seq);
        if (ev == KK_EV_ON) voice_on(m, m->clk.note, m->clk.accent, 1);
        else if (ev == KK_EV_LEGATO) voice_on(m, m->clk.note, m->clk.accent, 0);
        else if (ev == KK_EV_OFF) voice_off(m);
        fe = kk_env_run(&m->fenv);
        le = kk_env_run(&m->lenv);
        m->note_q16 += KK_MUL(m->target_q16 - m->note_q16, m->glide_k, 30);
        /* the noise, white and a pink-ish third of it */
        nz = kk_noise(&m->seed);
        m->pink[0] += (nz - m->pink[0]) >> 2;
        m->pink[1] += (m->pink[0] - m->pink[1]) >> 4;
        /* the modulation: OSC 3 against noise, last sample's OSC 3 */
        o3 = wave(m->ph[2], m->inc[2], p->o3_wave, 1);
        mod = KK_MUL(o3, Q16 - mix_n, 16) + KK_MUL(m->pink[1] * 2, mix_n, 16);
        if ((i & 7u) == 0) {                    /* the increments and the cutoff every eight samples */
            int32_t nq = m->note_q16 + m->bend_q16 + KK_MUL(mod >> 4, mod_pitch, 16);
            int32_t cut;
            m->inc[0] = kk_inc_note(nq + off1);
            m->inc[1] = kk_inc_note(nq + off2);
            base = p->o3_kbd ? m->note_q16 + m->bend_q16 : 60 * Q16;   /* off the keyboard: a fixed C4, the RANGE and TUNE moving it */
            m->inc[2] = kk_inc_note(base + off3);
            cut = cut_base + KK_MUL(m->note_q16 - 60 * Q16, kbd, 16) + KK_MUL(fe >> 14, contour + m->accent_q16 * 24, 16)
                + KK_MUL(mod >> 4, mod_filt, 16);
            if (m->cutoff_offset) {
                cut += m->cutoff_offset;
                m->cutoff_offset -= m->cutoff_step;
                if ((m->cutoff_step > 0 && m->cutoff_offset < 0) ||
                    (m->cutoff_step < 0 && m->cutoff_offset > 0)) m->cutoff_offset = 0;
            }
            kk_ladder_tune(&m->vcf, cut);
            /* With the filter as the oscillator, compensate for loss of loop gain
             * as cutoff rises. Convert g from Q30 to Q16, limit boost to 0.25. */
            if (filter_only) {
                int32_t boost = (m->vcf.g >> 12) - (m->vcf.g >> 15);
                feedback = m->k_res + (boost > 16384 ? 16384 : boost);
            }
        }
        o1 = wave(m->ph[0], m->inc[0], p->o1_wave, 0);
        o2 = wave(m->ph[1], m->inc[1], p->o2_wave, 0);
        m->ph[0] += m->inc[0]; m->ph[1] += m->inc[1]; m->ph[2] += m->inc[2];
        /* the mixer: the three, the noise, the output looped into the external input */
        mix = KK_MUL(o1, l1, 16) + KK_MUL(o2, l2, 16) + KK_MUL(o3, l3, 16) + KK_MUL(nz, ln, 16)
            + KK_MUL(m->fb, loop, 15);
        if (lr) mix += KK_MUL(KK_MUL(o1, o2, 20), lr, 16);   /* the ring modulator: the sum and difference tones */
        /* the mixer's levels sum hot into the ladder, as on the instrument: three at full drive it */
        x = KK_MUL(mix, Q16 / 3 + (loop >> 1), 16);
        y = kk_ladder_run(&m->vcf, x, feedback);
        m->fb = y;
        /* the VCA, the accent, the volume, the DC, the output stage */
        s = KK_MUL(KK_MUL(y, le >> 10, 20), vol + (m->accent_q16 >> 1), 16);
        /* the echo, a tape's: at a quarter of the rate, each repeat darker. The tape runs with the echo off too (its
         * level 0), without its repeats: turned up again, it repeats what was just played, not what was when it was
         * turned off, nor what built up meanwhile */
        m->e_acc += s;
        if (++m->esub == 4u) {
            int32_t a = m->echo[(m->epos - m->e_d) & (MM_ECHO - 1u)] * 32, w;
            m->e_lp += KK_MUL(a - m->e_lp, 30000, 16);
            w = (m->e_acc >> 2) + (m->e_mix ? KK_MUL(m->e_lp, m->e_fb, 16) : 0);
            m->echo[m->epos & (MM_ECHO - 1u)] = (int16_t)(w > 32767 * 32 ? 32767 : w < -32767 * 32 ? -32767 : w / 32);
            m->epos++;
            m->esub = 0;
            m->e_acc = 0;
            m->e_t = KK_MUL(m->e_lp, m->e_mix, 16);
        }
        m->e_o += (m->e_t - m->e_o) >> 2;
        s += m->e_o;
        s = kk_dc_run(&m->dc, s);
        s = kk_out(s);
        out[2 * i] += s;
        out[2 * i + 1] += s;
    }
}
