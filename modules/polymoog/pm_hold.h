/* SPDX-License-Identifier: GPL-3.0-only */
/* Optional polyphonic hold with a clocked triangle filter. Capture running
 * pulse phases before note-off. The lead retains all six playable voices.
 * CC 103 arms a capture and sets level, 102 captures (0 cancels), 104/105
 * set low/high cutoff in MIDI units, 106 sets half-period in sixteenths,
 * 107 sets initial rise in sixteenths, 108 sets duration in quarter notes.
 * CC 109..111 set alternate keys for every second pulse (zero omits a key).
 * CC 112 starts a final full triangle after a delay in beats. CC 113
 * sets eighth-note gate depth. CC 114/115 set final peak and half span.
 * Re-arm for each capture. Stop and missing MIDI clocks release the layer. */
typedef struct {
    uint32_t ph[3], inc[3], initial[3], alt[3], width, idle;
    kk_svf_t filter;
    kk_dc_t dc;
    int32_t amp, coeff, target, bias;
    uint16_t tick;
    uint8_t count, armed, level, low, high, half, rise, length, delay, depth, peak, span, gate, pulsing, captured, nalt;
} pm_hold_t;
static pm_hold_t pad;
static void pad_end(void) { pad.armed = pad.level = 0; }
static void pad_clock(void)
{
    uint32_t t, span, up, phase;
    int32_t pitch;
    if (!pad.level) return;
    pad.idle = 0;
    t = pad.tick++;
    if (t >= 24u * pad.length) { pad_end(); return; }
    span = 6u * pad.half;
    up = 6u * pad.rise;
    uint32_t high = pad.high;
    if (pad.delay && t >= 24u * pad.delay) {
        t -= 24u * pad.delay;
        if (pad.span) span = pad.span * 6u;
        if (pad.peak) high = pad.peak;
        up = span;
        pad.pulsing = 1;
        /* Switch inside the quiet part of the gate, preserving phase. */
        if (pad.nalt && t % 12u == 3u) {
            uint32_t other = (t / 12u) & 1u;
            pad.count = other ? pad.nalt : pad.captured;
            for (uint32_t k = 0; k < pad.count; k++)
                pad.inc[k] = other ? pad.alt[k] : pad.initial[k];
        }
        pad.gate = t % 12u < 6u ? pad.depth : 0;
    }
    phase = (t + 2u * span - up % (2u * span)) % (2u * span);
    if (phase > span) phase = 2u * span - phase;
    /* Meet the trough continuously before the last pass. */
    if (!pad.pulsing && pad.delay && t + 72u > 24u * pad.delay)
        phase += (span-phase) * (t + 72u - 24u*pad.delay) / 72u;
    pitch = (int32_t)high * Q16 -
        (int32_t)phase * ((int32_t)high - (int32_t)pad.low) * (Q16 / 4) / (int32_t)span * 4;
    pad.target = (int32_t)(((int64_t)kk_hz(pitch) * 76491) >> 16);
}
static void pad_cc(uint32_t c, uint32_t v)
{
    uint32_t i;
    if (c == 103u) {
        pad.armed = v;
        pad.nalt = 0;
        pad.alt[0] = pad.alt[1] = pad.alt[2] = 0;
        pad.delay = pad.depth = pad.peak = pad.span = 0;
        return;
    }
    if (c == 104u) { pad.low = v > 120 ? 120 : v; return; }
    if (c == 105u) { pad.high = v > 120 ? 120 : v; return; }
    if (c == 106u) { pad.half = v ? v : 1; return; }
    if (c == 107u) { pad.rise = v; return; }
    if (c == 108u) { pad.length = v; return; }
    if (pad.armed && c >= 109u && c <= 111u)
        pad.alt[c-109u] = v ? kk_inc_note((int32_t)v * Q16) : 0;
    if (pad.armed && c == 112u) pad.delay = v;
    if (pad.armed && c == 113u) pad.depth = v;
    if (pad.armed && c == 114u) pad.peak = v > 120 ? 120 : v;
    if (pad.armed && c == 115u) pad.span = v;
    if (c != 102u) return;
    if (!v) { pad_end(); return; }
    if (!pad.armed || !pad.half || !pad.length) return;
    pad.count = 0;
    for (i = 0; i < PM_VOICES && pad.count < 3; i++) {
        pm_voice_t *voice = &pm.v[i];
        if (!voice->gate || !voice->inc1) continue;
        pad.ph[pad.count] = voice->ph1;
        pad.inc[pad.count++] = voice->inc1;
    }
    pad.captured = pad.count;
    for (i = 0; i < 3; i++) {
        pad.initial[i] = pad.inc[i];
        if (pad.alt[i]) pad.alt[pad.nalt++] = pad.alt[i];
    }
    pad.level = pad.count ? pad.armed : 0;
    pad.armed = 0;
    pad.width = (uint32_t)pm.patch.pw * 655u << 16;
    pad.bias = (int32_t)(pad.width >> 11) - Q20;
    pad.gate = pad.pulsing = 0;
    pad.tick = 0;
    pad_clock();
    pad.coeff = pad.target;
}
static void pad_render(int32_t *out, uint32_t n)
{
    uint32_t j, k;
    if (!pad.level && !pad.amp) return;
    if ((pad.idle += n) > KK_SR / 5u) pad_end();
    for (j = 0; j < n; j++) {
        int32_t x = 0, y, goal = (int32_t)pad.level * 65536;
        if (pad.pulsing) {
            goal = (goal >> 7) * (128-pad.gate);
            if (pad.depth) goal += 3 * (goal >> 4); /* +1.49 dB on gated sweep only */
        }
        pad.amp += (goal - pad.amp) >> (pad.pulsing ? 9 : (goal ? 12 : 14));
        if (!pad.level && !pad.amp) break;
        pad.coeff += (pad.target - pad.coeff) >> 10;
        for (k = 0; k < pad.count; k++) {
            x += kk_pulse(pad.ph[k], pad.inc[k], pad.width) - pad.bias;
            pad.ph[k] += pad.inc[k];
        }
        kk_svf_run(&pad.filter, x / 8, pad.coeff, Q16 * 14 / 100);
        y = kk_out(kk_dc_run(&pad.dc, KK_MUL(pad.filter.lp, pad.amp >> 10, 16)));
        out[2*j] += y;
        out[2*j+1] += y;
    }
}
