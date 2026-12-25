/* SPDX-License-Identifier: GPL-3.0-only */
/* MIDI snare overtone bank. CC86 amount, CC87 fundamental in MIDI notes.
 * Four overlapping, independently windowed harmonics. */
static struct {
    unsigned level, key, time, phase, inc;
    int32_t gain;
} ring;
static void ring_hit(uint32_t velocity)
{
    if (!ring.level) return;
    ring.inc = kk_inc_note((int32_t)ring.key*Q16);
    ring.phase = ring.time = 0;
    ring.gain = (int32_t)(velocity * ring.level * 6u / 16u);
}
static int32_t ring_window(int32_t t, int32_t center, int32_t width)
{
    int32_t dist = t>center ? t-center : center-t;
    if (dist>=width) return 0;
    return (Q20+kk_sin(0x40000000u+(uint32_t)dist*(0x80000000u/(uint32_t)width)))>>1;
}
static void ring_render(int32_t *out, uint32_t n)
{
    if (!ring.gain) return;
    int32_t gain=KK_MUL(ring.gain,rd.ch_vol,16);
    for (unsigned j=0;j<n;j++){
        int32_t t=(int32_t)ring.time++;
        if (t>=11500) { ring.gain=0; break; }
        uint32_t phase=ring.phase;
        ring.phase+=ring.inc;
        int32_t v=KK_MUL(kk_sin(phase*4u),ring_window(t,440,1140),20);
        v+=KK_MUL(kk_sin(phase*3u),ring_window(t,2210,1920),20);
        v+=KK_MUL(kk_sin(phase*2u),ring_window(t,3880,2670),21);
        v+=KK_MUL(kk_sin(phase),ring_window(t,2280,2160),22);
        v+=KK_MUL(kk_sin(phase*3u),ring_window(t,7410,2650),22);
        v+=KK_MUL(kk_sin(phase*2u),ring_window(t,8820,2670),23);
        int32_t y=kk_out(KK_MUL(v,gain,16));
        out[2*j]+=y;out[2*j+1]+=y;
    }
}
