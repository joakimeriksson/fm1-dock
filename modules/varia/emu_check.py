#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's editor in fm1-emu: each scenario plays the panel (fm1-live's key script) and checks what the audio does.
    modules/varia/emu_check.py [NAME ...]        (build/fm1-dock.fwsc with VARIA: ./build.sh --modules varia --only)
Scenarios: cutoff (EDIT's filter page on a held note), mute (SEL), form (a new waveform while the note plays
on), tempo (GLO's tempo: the step pattern's length), mono (GLO: mono + portamento), save (SAVE, then a
restart from the same flash: the patch comes back); the MFX: mfxold (patches without one play as before, sample for
sample, against build/fm1-dock-base.fwsc), mfxtypes (each type changes the sound; four parts with four at once),
mfxpage (GLO held: the MFX page, a type picked on a held note, no blank frame while knobs turn, SAVE keeps it; the
SMK-37's fader edits it); delay (the echoes in time, long times at slow tempos), unilean (a unison as loud left as
right), splitedit (an edit on a held unison note), mixkeep (a song's mix given back), mixch10 (channel 10's mix CCs),
swingclk (a song by MIDI clock: its setup, swing, an odd pattern), songtime (its own clock: swing's tempo, going
round), mixhand (the user's mix changed and saved while a song plays), mixclock (the delay by MIDI clock), mixtail (the
reverb over a patch change), image (WIDTH on legato notes, with the EQ, very high), kitrest (the kit after a pause). Ids: buttons SEL 3, ENV 4, LFO 5, EDIT 6, GLO 7, SAVE 9,
PLAY 12; encoders e0 SELECT, e1 ALGORITHM, e2..e5 KNOB1..4, e6 PRESETS; key k is 14 + k."""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "modules/varia"))
sys.path.insert(0, str(ROOT / "modules/varia/tools"))
PICK = ["600:8", "2300:8^", "2700:e0:1", "3000:12", "3100:12^"]
SR = 44100


def press(keys):
    """a button entry `ms:id` (buttons are ids < 14) is pressed and let go 50 ms later (a repeat is a new press),
    unless the script lets it go itself (`ms:id^`: held)"""
    out, held = [], {k.split(":", 1)[1][:-1] for k in keys if k.endswith("^")}
    for k in keys:
        t, rest = k.split(":", 1)
        out.append(k)
        if rest.isdigit() and int(rest) < 14 and rest not in held and not k.startswith(("600:", "2300:", "3000:", "3100:")):
            out.append(f"{int(t) + 50}:{rest}^")
    return sorted(out, key=lambda e: int(e.split(":")[0]))


def run(keys, ms, out, flash=None, fwsc="build/fm1-dock.fwsc"):
    keys = press(keys) if "smk" not in fwsc else sorted(keys, key=lambda e: int(e.split(":")[0]))
    cmd = [sys.executable, str(ROOT / "tools/dock.py"), "emu", "--fwsc", str(ROOT / fwsc), "--ms",
           str(ms), "--keys", ",".join(keys), "--out", str(out)] + (["--flash", str(flash)] if flash else [])
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)
    sr, d = wavfile.read(out / "audio.wav")
    return d.mean(axis=1) / 32768, (out / "log.txt").read_text()


def rms_db(x, a, b):
    s = x[int(a * SR):int(b * SR)]
    return 10 * np.log10(np.mean(s ** 2) + 1e-12)


def centroid(x, a, b):
    s = x[int(a * SR):int(b * SR)]
    S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
    f = np.fft.rfftfreq(len(s), 1 / SR)
    return float((S * f).sum() / S.sum())


def odd_even(x, a, b, f0):
    """the 2nd harmonic against the 3rd (a pulse at PW 48 has both; a triangle almost no even ones)"""
    s = x[int(a * SR):int(b * SR)]
    S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
    f = np.fft.rfftfreq(len(s), 1 / SR)
    h = lambda k: S[np.argmin(np.abs(f - k * f0))]
    return 20 * np.log10(h(2) / h(3))


def check(name, ok, msg):
    print(f"{'PASS' if ok else 'FAIL'}  {name:7} {msg}")
    return ok


def s_cutoff(wd):
    # Saw Bass held; EDIT, PRESETS +2 (FILTER), KNOB3 +40 clicks (CUTOFF +160)
    x, _ = run(PICK + ["4500:26", "5500:6", "5600:e6:2", "6500:e4:40", "8500:26^"], 9000, wd)
    a, b = centroid(x, 5.9, 6.4), centroid(x, 7.0, 7.5)
    return check("cutoff", b > a * 1.3, f"brightness {a:.0f} -> {b:.0f} Hz after CUTOFF +160 on the held note")


def s_mute(wd):
    # Brass Stab (patch 7: two saws), held; SEL, SELECT +1 (partial 1), KNOB2 +1 (mute), later KNOB2 -1
    x, _ = run(PICK + ["4000:e0:6", "5000:26", "6000:3", "6100:e0:1", "6500:e3:1", "7500:e3:-1", "9000:26^"], 9500, wd)
    a, m, b = rms_db(x, 6.0, 6.4), rms_db(x, 6.7, 7.3), rms_db(x, 7.8, 8.5)
    return check("mute", m < a - 2 and abs(b - a) < 1.5, f"level {a:.1f} -> {m:.1f} (partial 1 muted) -> {b:.1f} dB")


def s_form(wd):
    # Pulse Lead (patch 3: an analytic pulse), held; EDIT (OSC), KNOB1 +1 (SQR -> TRI)
    x, log = run(PICK + ["4000:e0:2", "5000:26", "6000:6", "6500:e2:1", "9000:26^"], 9500, wd)
    # (the brightness: the pulse's 2nd harmonic depends on where its free-running PWM is, since notes take the
    # LFOs' running clock)
    a, b = centroid(x, 5.8, 6.4), centroid(x, 7.5, 8.5)
    gap = rms_db(x, 6.45, 7.4)
    return check("form", b < a * 0.7 and gap > rms_db(x, 5.8, 6.4) - 6,
                 f"brightness {a:.0f} -> {b:.0f} Hz (pulse -> triangle), no gap")


def step_period(x, t0, t1):
    """the step pattern's period: the loudness envelope's autocorrelation peak (2 .. 4 s)"""
    hop = 441
    s = x[int(t0 * SR):int(t1 * SR)]
    env = np.array([np.sqrt(np.mean(s[i:i + hop] ** 2)) for i in range(0, len(s) - hop, hop)])
    env = env - env.mean()
    ac = np.correlate(env, env, "full")[len(env) - 1:]
    lo, hi = int(1.5 / 0.01), min(len(ac) - 1, int(4.0 / 0.01))
    return (lo + int(np.argmax(ac[lo:hi]))) * 0.01


def s_tempo(wd):
    # Step Bass (patch 8) at 120 BPM: a 16-step cycle of 2 s; GLO x4 (the TEMPO page), KNOB1 -30 (90 BPM): 2.67 s
    x1, _ = run(PICK + ["4000:e0:7", "5000:26", "12500:26^"], 13000, wd)
    p1 = step_period(x1, 5.3, 12.3)
    x2, _ = run(PICK + ["4000:e0:7", "4200:7", "4300:7", "4400:7", "4500:7", "4800:e2:-30", "5000:26", "12500:26^"], 13000, wd)
    p2 = step_period(x2, 5.3, 12.3)
    return check("tempo", abs(p1 - 2.0) < 0.05 and abs(p2 - 2.667) < 0.07, f"step cycle {p1:.2f} s at 120 BPM, {p2:.2f} s at 90")


def s_mono(wd):
    # Saw Bass; GLO, GLO (MONO page): MONO on, LEGATO on, PORTA on, TIME +40; then two overlapping keys
    keys = PICK + ["4000:7", "4100:7", "4300:e2:1", "4400:e3:1", "4500:e4:1", "4600:e5:40",
                   "5500:14", "6500:26", "8000:26^", "8100:14^"]
    x, _ = run(keys, 9000, wd)

    def pitch(a, b):
        s = x[int(a * SR):int(b * SR)]
        S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
        f = np.fft.rfftfreq(len(s), 1 / SR)
        S[f < 60] = 0
        return f[np.argmax(S)]
    lo, mid, hi = pitch(6.0, 6.45), pitch(6.52, 6.62), pitch(7.3, 7.9)
    return check("mono", hi > lo * 1.8 and lo * 1.05 < mid < hi * 0.97,
                 f"legato glide: {lo:.0f} Hz, {mid:.0f} Hz just after the second key, then {hi:.0f} Hz (an octave)")


def s_save(wd):
    flash = Path(wd) / "flash.bin"
    if flash.exists():
        flash.unlink()
    # Glass Bell (patch 6); EDIT, FILTER page, CUTOFF -60; SAVE, K2 +1 (the name's first letter), SAVE again
    run(PICK + ["4000:e0:5", "4500:6", "4600:e6:2", "4800:e4:-60", "5500:9", "5800:e3:1", "6500:9"], 10000, wd, flash)   # (the host writes the settings record ~2 s later)
    log1 = (Path(wd) / "log.txt").read_text()
    x, log = run(["4000:26", "5500:26^"], 6500, wd, flash)   # (the dock starts what played last: VARIA)
    return check("save", "varia: saved" in log1 and "varia: ready" in log and rms_db(x, 4.1, 5.4) > -70,
                 f"stored; after a restart from the same flash VARIA plays it (screen: {wd}/panel.png)")


def pitch(x, a, b):
    s = x[int(a * SR):int(b * SR)]
    S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
    f = np.fft.rfftfreq(len(s), 1 / SR)
    S[f < 40] = 0
    return f[np.argmax(S)]


MATRIX = ["5500:6", "6200:6^"]                  # EDIT held 0.7 s: MATRIX (slot 1)


def s_mtx_vel(wd):
    # Saw Bass, a key at velocity 127 held; MATRIX: KNOB1 +1 (VELO), KNOB2 +4 (CUTOFF), KNOB3 -10: darker at once
    x, _ = run(PICK + ["4500:m90307f"] + MATRIX + ["6400:e2:1", "6600:e3:4", "6800:e4:-10", "8500:m80307f"], 9000, wd)
    a, b = centroid(x, 4.9, 5.4), centroid(x, 7.3, 7.9)
    la, lb = rms_db(x, 4.9, 5.4), rms_db(x, 7.3, 7.9)
    return check("mtxvel", b < a * 0.8 and lb > la - 30,
                 f"VELO -> CUTOFF -10 on the held note: brightness {a:.0f} -> {b:.0f} Hz ({la:.1f} -> {lb:.1f} dB)")


def s_mtx_lfo(wd):
    # Saw Bass, held; MATRIX: LFO1 -> PW +63: the saw's shape moves (its 2nd harmonic against the 3rd swings)
    x, _ = run(PICK + ["4500:m90307f"] + MATRIX + ["6400:e2:3", "6600:e3:1", "6800:e4:63", "9500:m80307f"], 10000, wd)
    f0 = 440 * 2 ** ((48 - 69) / 12)
    spread = lambda a, b: np.std([odd_even(x, t, t + 0.1, f0) for t in np.arange(a, b, 0.1)])
    s0, s1 = spread(4.9, 5.5), spread(7.2, 9.3)
    return check("mtxlfo", s1 > s0 + 2, f"LFO1 -> PW +63: the pulse's 2nd/3rd harmonic swing {s0:.1f} -> {s1:.1f} dB (std)")


def s_mtx_mod(wd):
    # Saw Bass held; MATRIX: KNOB1 +10 (CC1 MOD), KNOB2 +3 (PITCH), KNOB3 +63; then the mod wheel up: an octave
    x, _ = run(PICK + ["4500:m903064"] + MATRIX + ["6400:e2:10", "6600:e3:3", "6800:e4:63", "7500:mb0017f", "9000:m803000"], 9500, wd)
    a, m, b = pitch(x, 4.9, 5.4), pitch(x, 6.9, 7.4), pitch(x, 8.0, 8.8)
    return check("mtxmod", abs(m / a - 1) < 0.02 and 1.9 < b / a < 2.1,
                 f"MOD -> PITCH +63: {a:.0f} Hz, {m:.0f} with the wheel down, {b:.0f} up")


def s_mtx_save(wd):
    flash = Path(wd) / "flash.bin"
    if flash.exists():
        flash.unlink()
    # as mtxvel, then SAVE, SAVE: a new patch; a restart plays it: velocity 127 darker than the patch it came from
    x0, _ = run(PICK + ["4500:m90307f", "5500:m80307f"], 6000, wd)
    base = centroid(x0, 4.9, 5.4)
    run(PICK + MATRIX + ["6400:e2:1", "6600:e3:4", "6800:e4:-8", "7500:9", "8000:9"], 11000, wd, flash)
    log1 = (Path(wd) / "log.txt").read_text()
    x, _ = run(["4000:m90307f", "5500:m80307f"], 6000, wd, flash)
    c = centroid(x, 4.4, 4.9)
    return check("mtxsave", "varia: saved" in log1 and c < base * 0.9 and rms_db(x, 4.4, 4.9) > -60,
                 f"saved; after a restart VELO -> CUTOFF plays: brightness {base:.0f} (the patch) -> {c:.0f} Hz (saved)")


SMK = "build/fm1-dock-smk37.fwsc"
SPICK = ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:2", "2600:scale", "2700:scale^"]   # VARIA: the list's second


def btn(t, name):
    return [f"{t}:{name}", f"{t + 60}:{name}^"]


def s_fad_page(wd):
    # SMK: Saw Bass (its filter envelope at its sustain by 5 s: a steady brightness; cutoff 520 = fader 65), PLAY page,
    # a key held; fader 1 (CUTOFF in PAGE) to 300 (37: below, never met: nothing), then 700 (87: crossed, taken
    # over), then 450 (56: below the patch's)
    x, _ = run(SPICK + ["3800:k17@100", "6000:a16:300", "7500:a16:700", "9000:a16:450", "10500:k17^"], 11000, wd, fwsc=SMK)
    # (0.3 s windows clear of each move: the audio runs about 0.3 s ahead of the key script's times)
    a, b, c, d = centroid(x, 5.5, 5.8), centroid(x, 6.5, 6.8), centroid(x, 8.0, 8.3), centroid(x, 9.4, 9.7)
    return check("fadpage", abs(b / a - 1) < 0.08 and c > a * 1.15 and d < a * 0.95 and d < c * 0.75,
                 f"fader 1: {a:.0f} Hz, below the value (not met) {b:.0f}, crossed it {c:.0f}, then down {d:.0f}")


def s_fad_perf(wd):
    # SMK: EDIT's OSC page (PAGE: fader 1 would be FORM); FADER BANK -> PERF: fader 1 is the cutoff; the form stays
    x, _ = run(SPICK + ["3400:e1:3", "4000:k17@100"] + btn(4300, "para") + btn(4600, "fader bank")
               + ["5000:a16:300", "5400:a16:700", "5800:a16:1023", "8000:k17^"], 8500, wd, fwsc=SMK)
    a, b = centroid(x, 4.4, 4.9), centroid(x, 6.5, 7.5)
    return check("fadperf", b > a * 1.3, f"PERF: fader 1 up (cutoff), brightness {a:.0f} -> {b:.0f} Hz (OSC page's FORM untouched)")


def s_fad_mix(wd):
    # SMK: FADER BANK twice -> MIX: fader 1 is partial 1's level: up to meet it (127), then down to 0
    x, _ = run(SPICK + ["3400:e1:3", "4000:k17@100"] + btn(4300, "fader bank") + btn(4500, "fader bank")
               + ["5000:a16:1023", "6000:a16:0", "8000:k17^"], 8500, wd, fwsc=SMK)
    a, b = rms_db(x, 5.2, 5.8), rms_db(x, 6.5, 7.5)
    return check("fadmix", b < a - 20, f"MIX: fader 1 (partial 1's level) met at the top, then down: {a:.1f} -> {b:.1f} dB")


def s_xbtn(wd):
    # SMK: KNOB BANK (partial 1), > x3 (SEL, EDIT OSC, EDIT OSC 2): the screen; then the step editor and a pad
    run(SPICK + btn(4000, "knob bank") + btn(4300, ">") + btn(4600, ">") + btn(4900, ">"), 5600, wd, fwsc=SMK)
    import shutil
    shutil.copy(Path(wd) / "panel.png", Path(wd) / "nav.png")
    run(SPICK + btn(4000, "note repeat") + btn(4300, "note repeat") + ["5000:a10:700", "5200:a10:0"], 6000, wd, fwsc=SMK)
    return check("xbtn", True, f"screens to look at: {wd}/nav.png (P1, EDIT OSC 2 2/5, FADER bar), {wd}/panel.png "
                 "(the step editor, step 11 picked by the bottom row's 3rd pad)")


def onsets(x, t0, t1):
    """where each note starts: the loudness (0.25 ms steps) rising fastest, 3 dB in 4 ms or more, one a 40 ms"""
    hop = 22
    s = x[int(t0 * SR):int(t1 * SR)]
    env = np.sqrt(np.convolve(s ** 2, np.ones(20 * hop) / (20 * hop), "same")[::hop]) + 1e-9   # (10 ms: a low
    # note's own waveform is no onset)
    db = 20 * np.log10(env)
    rise = db[20:] - db[:-20]
    out, last = [], -1e9
    for i in np.argsort(-rise):
        if rise[i] < 6:
            break
        t = (i + 10) * hop / SR
        if all(abs(t - u) > 0.04 for u in out):
            out.append(t)
    out = sorted(out)
    # each, sharpened: the first sample over half way up its rise
    res = []
    for t in out:
        a, b = int((t - 0.012) * SR), int((t + 0.012) * SR)
        seg = np.abs(s[max(a, 0):b])
        e = np.maximum.accumulate(seg)
        k = np.flatnonzero(e > 0.5 * (e[-1] + e[0]))
        res.append(t0 + (max(a, 0) + (k[0] if len(k) else 0)) / SR)
    return np.array(res)


def click_saw(wd, fw="build/fm1-dock.fwsc"):
    """a flash with VARIA and one more patch (the 10th): a plain saw, no attack, no release, the filter open: each
    note's start and end sharp (made here from vapatch's fields; send.py puts it in the banks)"""
    import struct
    sys.path.insert(0, str(ROOT / "modules/varia/tools"))
    import vapatch as V
    import vapz as Z
    flash = Path(wd).parent / f"emu-check-clicksaw-{Path(fw).stem}.bin"
    if fw in getattr(click_saw, "done", set()):
        return flash
    NC, NP = len(V.COMMON), len(V.PARTIAL)
    vals = list(Z.DEFAULT)
    for k, v in {"UNISON_SW": 0, "ANALOG_FEEL": 0, "LEVEL": 110}.items():
        vals[V.COMMON.index(k)] = v
    for i in range(4):
        vals[NC + i * NP] = 0
    for k, v in dict(INCL=1, OSC_KIND=0, VA_FORM=0, PW=64, LEVEL=127, FMODE=0, SVF_TYPE=1, CUTOFF=1023, RESO=0, ADSR=1,
                     AENV_T1=0, AENV_T3=0, AENV_T4=0, AENV_L1=1023, AENV_L2=1023, AENV_L3=1023, FENV_DEPTH=0, PIT_RND=0,
                     OSC_ATT=255, WAV_GAIN=2).items():
        vals[NC + V.PARTIAL.index(k)] = v
    vap = Path(wd).parent / "clicksaw.vap"
    vap.write_bytes(V.MAGIC + b"CLICK SAW       " + struct.pack(f"<{len(vals)}h", *vals))
    if flash.exists():
        flash.unlink()
    subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(vap), "--emu", "--no-note", "--flash",
                    str(flash), "--fwsc", str(ROOT / fw)], check=True, capture_output=True)
    click_saw.done = getattr(click_saw, "done", set()) | {fw}
    return flash


def arun(wd, keys, ms, fw="build/fm1-dock.fwsc"):
    """the click saw (VARIA starts with the flash: SELECT -1, the 10th patch), the arp on, then keys"""
    f = Path(wd) / "flash.bin"
    f.write_bytes(click_saw(wd, fw).read_bytes())
    return run(["2500:e0:-1", "3500:10"] + keys, ms, wd, f, fwsc=fw)


def s_arp_time(wd, fw="build/fm1-dock.fwsc", tag="arptime"):
    # the arp on (UP, 1/16, gate 50 %, 120 BPM), one key held 4 s: a note every 125 ms
    x, _ = arun(wd, ["4500:m903c64", "8700:m803c00"], 9200, fw)
    on = onsets(x, 4.4, 8.8)
    d = np.diff(on)
    k = np.round((on - on[0]) / 0.125)
    err = (on - on[0]) - k * 0.125
    jit = (err.max() - err.min()) * 1000
    return check(tag, len(on) >= 30 and abs(np.median(d) - 0.125) < 0.001,
                 f"{len(on)} notes, median {np.median(d) * 1000:.2f} ms apart (1/16 at 120 BPM: 125), "
                 f"onsets {jit:.2f} ms peak to peak off the grid")


def f0_ac(x, a, b):
    """a note's pitch: the autocorrelation's first peak (a short window, a precise lag)"""
    s = x[int(a * SR):int(b * SR)]
    s = s - s.mean()
    ac = np.correlate(s, s, "full")[len(s) - 1:]
    lo, hi = int(SR / 1000), int(SR / 60)
    k = lo + int(np.argmax(ac[lo:hi]))
    if 1 <= k < len(ac) - 1:                    # (between two lags)
        y0, y1, y2 = ac[k - 1], ac[k], ac[k + 1]
        k = k + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)
    return SR / k


def s_arp_modes(wd):
    # a C E G chord held (played C G E), 2 octaves (ARP again: its page; KNOB2 +1), each mode (KNOB1): a cycle of
    # its notes (the keys land one after another: the cycle is read once it has all three)
    cyc = {0: [48, 52, 55, 60, 64, 67], 1: [67, 64, 60, 55, 52, 48], 2: [48, 52, 55, 60, 64, 67, 64, 60, 55, 52],
           3: [48, 52, 55, 60, 64, 67, 67, 64, 60, 55, 52, 48], 5: [48, 55, 52, 60, 67, 64]}
    ok, msg = True, []
    for mode, c in cyc.items():
        keys = ["3800:10", f"4000:e2:{mode}", "4100:e3:1", "4500:m903064", "4500:m903764", "4500:m903464",
                "8000:m803000", "8000:m803700", "8000:m803400"]
        x, _ = arun(wd, keys, 8400)
        on = onsets(x, 4.4, 7.9)
        got = [int(round(69 + 12 * np.log2(f0_ac(x, t + 0.003, t + 0.055) / 440))) for t in on][4:4 + 2 * len(c)]
        good = len(got) == 2 * len(c) and any(got == (c[r:] + c[:r]) * 2 for r in range(len(c)))
        ok &= good
        msg.append(f"{['UP', 'DOWN', 'UP-DN', 'UP-DN2', '', 'PLAYED'][mode]} {'ok' if good else got}")
    return check("arpmode", ok, "; ".join(msg) + " (C3 E3 G3 played C G E, 2 octaves: two cycles each)")


def s_arp_swing(wd):
    # SWING 66 % (ARP page 2: KNOB1 +16): a pair's first step 0.66 of the pair
    x, _ = arun(wd, ["3800:10", "4000:e6:1", "4100:e2:16", "4500:m903c64", "8500:m803c00"], 9000)
    on = onsets(x, 4.4, 8.6)
    d = np.diff(on)
    m = min(len(d[0::2]), len(d[1::2]))
    r = np.median(d[0::2][:m] / (d[0::2][:m] + d[1::2][:m]))
    r = max(r, 1 - r)
    return check("arpswing", abs(r - 0.66) < 0.005, f"swing 66 %: a pair split {r:.3f} / {1 - r:.3f}")


def s_arp_clock(wd):
    # MIDI clock at 100 BPM (25 ms a clock), Start first: 1/16 = 6 clocks = 150 ms
    ticks = ["4400:mfa"] + [f"{4400 + 25 * k}:mf8" for k in range(0, 200)]
    x, _ = arun(wd, ticks + ["4600:m903c64", "9000:m803c00"], 9300)
    on = onsets(x, 4.6, 9.0)
    d = float(np.median(np.diff(on)))
    return check("arpclock", abs(d - 0.150) < 0.002, f"MIDI clock at 100 BPM: {len(on)} notes, {d * 1000:.1f} ms apart (150)")


def s_arp_save(wd):
    # the arp on, DOWN, 1/8; SAVE, SAVE (over the click saw); a restart: a held key arpeggiates, 250 ms apart
    f = Path(wd) / "flash.bin"
    f.write_bytes(click_saw(wd).read_bytes())
    run(["2500:e0:-1", "3500:10", "3800:10", "4000:e2:1", "4100:e4:-2", "5000:9", "5100:e4:1", "5500:9"], 11000, wd, f)
    log1 = (Path(wd) / "log.txt").read_text()
    x, _ = run(["4000:m903c64", "6500:m803c00"], 7000, wd, f)
    on = onsets(x, 3.9, 6.6)
    d = float(np.median(np.diff(on))) if len(on) > 2 else 0
    return check("arpsave", "varia: saved" in log1 and len(on) >= 8 and abs(d - 0.25) < 0.002,
                 f"after a restart the saved patch arpeggiates: {len(on)} notes, {d * 1000:.1f} ms apart (1/8: 250)")


def s_packs(wd):
    """packs replace every bank patch: 64, the same 64 again, 30, two single patches (appended), then 64 - the count
    after each from VARIA's log (made-up patches: a saw at 64 cutoffs, no tone of anyone's)"""
    import struct
    sys.path.insert(0, str(ROOT / "modules/varia/tools"))
    import vapatch as V
    import vapz as Z
    NC, NP = len(V.COMMON), len(V.PARTIAL)
    d = Path(wd) / "packs"
    for sub in ("p64", "p30", "one"):
        (d / sub).mkdir(parents=True, exist_ok=True)
        for f in (d / sub).glob("*.vap"):
            f.unlink()
    for i in range(66):
        vals = list(Z.DEFAULT)
        vals[NC + V.PARTIAL.index("INCL")] = 1
        vals[NC + V.PARTIAL.index("CUTOFF")] = 300 + 10 * i
        vals[NC + V.PARTIAL.index("RESO")] = 7 * i
        vap = V.MAGIC + f"PACK TEST {i:02d}".ljust(16).encode() + struct.pack(f"<{len(vals)}h", *vals)
        if i < 64:
            (d / "p64" / f"{i:02d}.vap").write_bytes(vap)
        if i < 30:
            (d / "p30" / f"{i:02d}.vap").write_bytes(vap)
        if i >= 64:
            (d / "one" / f"{i:02d}.vap").write_bytes(vap)
    flash = d / "flash.bin"
    if flash.exists():
        flash.unlink()
    got = []
    for what in ("p64", "p64", "p30", "one/64.vap", "one/65.vap", "p64"):
        subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(d / what), "--emu", "--no-note",
                        "--flash", str(flash)], capture_output=True)
        log = (ROOT / "build/emu-varia-send/log.txt").read_text(errors="replace")
        line = [ln for ln in log.splitlines() if "varia: pack in" in ln or "varia: patch in" in ln][-1:]
        got.append(int(line[0].split()[-1], 16) if line and "pack in" in line[0] else "kept" if line and "kept" in line[0] else "?")
    return check("packs", got == [64, 64, 30, "kept", "kept", 64],
                 f"after 64, 64, 30, a patch, a patch, 64: {got} (a pack replaces every bank patch)")


def s_multi(wd):
    """4 parts on MIDI channels 1..4: four made-up patches (a saw at 0, +7, +12, +19 semitones) picked for parts
    1..4 (PLAY's SELECT, then MULTI: FX, KNOB2..4); a C3 on each channel sounds at its part's pitch; channel 2's
    note-off leaves channel 1's same key sounding; after a restart the parts keep their patches"""
    import struct
    sys.path.insert(0, str(ROOT / "modules/varia/tools"))
    import vapatch as V
    import vapz as Z
    NC = len(V.COMMON)
    d = Path(wd) / "multi"
    d.mkdir(parents=True, exist_ok=True)
    for f in d.glob("*.vap"):
        f.unlink()
    for i, st in enumerate((0, 7, 12, 19)):
        vals = list(Z.DEFAULT)
        for k, v in {"INCL": 1, "CUTOFF": 1023, "RESO": 0, "PIT_CRS": st, "AENV_T4": 0}.items():
            vals[NC + V.PARTIAL.index(k)] = v
        (d / f"{i}.vap").write_bytes(V.MAGIC + f"MULTI {st:+d}".ljust(16).encode() + struct.pack(f"<{len(vals)}h", *vals))
    flash = d / "flash.bin"
    if flash.exists():
        flash.unlink()
    subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(d), "--emu", "--no-note", "--flash", str(flash)],
                   capture_output=True)
    hz = [440 * 2 ** ((48 + st - 69) / 12) for st in (0, 7, 12, 19)]
    keys = ["2500:e0:9", "3000:2", "3200:e3:10", "3300:e4:11", "3400:e5:12",
            "6000:m903064", "6000:m913064", "6000:m923064", "6000:m933064", "7500:m813000",
            "9000:m803000", "9000:m823000", "9000:m833000"]
    f = Path(wd) / "flash.bin"
    f.write_bytes(flash.read_bytes())
    x, _ = run(keys, 10500, wd, f)

    def level(a, b, h):
        s = x[int(a * SR):int(b * SR)]
        S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
        fr = np.fft.rfftfreq(len(s), 1 / SR)
        return 20 * np.log10(S[(fr > h * 0.98) & (fr < h * 1.02)].max() / S.max() + 1e-12)
    all4 = [level(6.6, 7.4, h) for h in hz]
    after = [level(7.9, 8.8, h) for h in hz]
    x2, _ = run(["3500:m913064", "4500:m813000"], 5000, wd, f)      # (restarted: part 2 keeps its patch)
    s2 = x2[int(3.7 * SR):int(4.4 * SR)]
    S2 = np.abs(np.fft.rfft(s2 * np.hanning(len(s2))))
    f2 = np.fft.rfftfreq(len(s2), 1 / SR)
    p2 = f2[np.argmax(S2 * (f2 > 60))]
    ok = all(v > -20 for v in all4) and after[1] < -30 and after[0] > -20 and abs(p2 / hz[1] - 1) < 0.03
    return check("multi", ok, f"parts 1-4 at C3: {[round(v) for v in all4]} dB (each its own pitch); after channel 2's "
                 f"note-off: {[round(v) for v in after]} (ch 1's C3 on); restarted, channel 2 plays {p2:.0f} Hz ({hz[1]:.0f})")


def s_keys(wd):
    """MULTI's KEYS (key_ch): from the multi scenario's flash (parts 1..4 a saw at 0, +7, +12, +19 semitones).
    FX three times (PATCHES, LEVELS, KEYS), KNOB1 +1: the keys play part 2; key 7 (C4) then sounds a G4 (+7), not
    a C4; KNOB1 -1 (part 1 again) and the same key sounds a C4; a key held across the change ends on the part it
    began on (nothing stays sounding)"""
    s_multi_flash = Path(wd) / "flash.bin"
    src = ROOT / "build" / "emu-check-multi" / "flash.bin"   # (multi's, after its run: the parts' patches kept)
    if not src.exists():
        s_multi(ROOT / "build" / "emu-check-multi")
    s_multi_flash.write_bytes(src.read_bytes())
    keys = ["3300:2", "3500:2", "3700:2", "3900:e2:1",
            "4000:21", "5000:21^",                  # key 7 on part 2
            "5500:e2:-1", "6000:21", "7000:21^",    # part 1
            "7500:e2:1", "8000:21", "8500:e2:-1", "9000:21^"]   # held across KEYS back to part 1
    x, log = run(keys, 10500, wd, s_multi_flash)

    def peak(a, b):
        s = x[int(a * SR):int(b * SR)]
        S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
        f = np.fft.rfftfreq(len(s), 1 / SR)
        return f[np.argmax(S * (f > 60))]
    c4, g4 = 440 * 2 ** ((60 - 69) / 12), 440 * 2 ** ((67 - 69) / 12)
    p2, p1, p3 = peak(4.3, 4.9), peak(6.3, 6.9), peak(8.6, 8.95)
    tail = rms_db(x, 9.6, 10.4)
    ok = abs(p2 / g4 - 1) < 0.03 and abs(p1 / c4 - 1) < 0.03 and abs(p3 / g4 - 1) < 0.03 and tail < -60
    return check("keys", ok, f"KEYS 2: {p2:.0f} Hz ({g4:.0f}); KEYS 1: {p1:.0f} Hz ({c4:.0f}); held across the change: "
                 f"{p3:.0f} Hz ({g4:.0f}), after its key up {tail:.0f} dB (silent)")


def s_arp_quant(wd):
    # the same on a build that starts the arp's notes on the 256-frame grid (build/fm1-dock-arpq.fwsc: -DARP_QUANT)
    s_arp_time(wd, "build/fm1-dock-arpq.fwsc", "arpquant")
    return True                                 # (a comparison: its jitter is the point, not a pass)


def ram(wd, name, n=4, fw="build/fm1-dock.fwsc"):
    """a static of VARIA's from the RAM at the run's end (module.syms: its address)"""
    import re
    syms = (ROOT / "build/modules/varia/module.syms").read_text()
    at = int(re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", syms, re.M).group(1), 16) - 0x01C00000
    return (Path(wd) / "ram.bin").read_bytes()[at:at + n]


FX4 = ["4000:2", "4200:2", "4400:2", "4600:2"]   # FX x4: MULTI's PATCHES, LEVELS, KEYS, then DRUMS (SOUND)
SEC_DRUMS = 12


def old_host(wd):
    """a host before 1.1 (fm1-dock v1.0.0: no key channel, no key_note), VARIA deployed into its flash through the DIN
    jack: build/fm1-dock-1.0.0.fwsc (the v1.0.0 tag's ./build.sh --modules none); None when it is not there"""
    fw = ROOT / "build/fm1-dock-1.0.0.fwsc"
    if not fw.exists():
        return None
    flash, dk = Path(wd) / "old-flash.bin", ROOT / "build/modules/varia.dock"
    if not flash.exists() or flash.stat().st_mtime < dk.stat().st_mtime:   # (VARIA deployed anew when it is built anew)
        if flash.exists():
            flash.unlink()
        r = subprocess.run([sys.executable, str(ROOT / "tools/dock.py"), "emu", "--fwsc", str(fw), "--ms", "90000",
                            "--deploy", str(ROOT / "build/modules/varia.dock"), "--flash", str(flash), "--out", str(wd)],
                           capture_output=True, text=True)
        if r.returncode or "varia: ready" not in (Path(wd) / "log.txt").read_text():
            raise SystemExit("VARIA did not deploy into the v1.0.0 host: " + (r.stdout + r.stderr)[-500:])
    return fw, flash


def s_drums_ui(wd):
    """the FM-1's way to DRUMS (no REC, no < >, no pads): FX x4 from PLAY is the DRUMS SOUND page; MULTI's KEYS on DRUMS
    (FX x3, KNOB1 +4), EDIT opens DRUMS; OCT- twice, the keys play the kit (key 7: 36, KICK), not the synth; and the same
    keys on a v1.0.0 host (no key channel): VARIA routes them to the kit itself"""
    ok = True
    run(PICK + FX4, 5500, wd)
    sec, pg = ram(wd, "sec")[0], ram(wd, "d_pg")[0]
    ok &= check("drumsui", sec == SEC_DRUMS and pg == 0, f"FX x4: page {sec} ({SEC_DRUMS}: DRUMS), drum page {pg + 1} (SOUND)")
    keys = ["4000:2", "4200:2", "4400:2", "4600:e2:4", "5000:6", "5600:0", "5800:0", "6500:21", "7000:21^"]
    x, _ = run(PICK + keys, 8000, wd)
    sec, k = ram(wd, "sec")[0], ram(wd, "settings", 24)[22]
    lv, c = rms_db(x, 6.4, 6.8), centroid(x, 6.4, 6.9)
    ok &= check("drumsui", sec == SEC_DRUMS and k == 4 and lv > -40 and c < 400,
                f"KEYS DRUMS ({k + 1}), EDIT: page {sec} (DRUMS); key 7 at OCT -2: {lv:.1f} dB, centroid {c:.0f} Hz (KICK)")
    o = old_host(wd)
    if o:
        fw, flash = o
        f = Path(wd) / "flash.bin"
        f.write_bytes(flash.read_bytes())
        x, _ = run(["4000:2", "4500:2", "5000:2", "5500:e2:4", "6000:0", "6400:0", "7000:21", "7500:21^"], 8500, wd, f,
                   fwsc=str(fw.relative_to(ROOT)))
        k = ram(wd, "settings", 24)[22]
        lv, c = rms_db(x, 6.9, 7.3), centroid(x, 6.9, 7.4)
        ok &= check("drumsui", k == 4 and lv > -40 and c < 400,
                    f"v1.0.0 host (no key channel): KEYS DRUMS ({k + 1}), key 7: {lv:.1f} dB, centroid {c:.0f} Hz (KICK)")
    else:
        print("skip  drumsui no build/fm1-dock-1.0.0.fwsc (the v1.0.0 tag's ./build.sh --modules none)")
    return ok


def s_drums(wd):
    """VARIA DRUMS: channel 10 plays the kit (a kick low, a closed hat high); in the step editor the pads (36..51 on
    channel 10) pick steps and play nothing, out of it they play again; the kit's settings (DRUMS page: KICK's TYPE,
    the kit's CHARACTER) survive a restart; a record from a VARIA without drums (24 bytes) reads as the STANDARD kit
    with VARIA's own settings kept (build/fm1-dock-nodrums.fwsc: VARIA built with -DVARIA_DRUMS=0)"""
    ok = True
    # 1. channel 10: KICK (36), CL HAT (42), SNARE (38); nothing before
    x, _ = run(PICK + ["4000:m99247f", "5000:m992a7f", "6000:m99267f"], 7000, wd)
    quiet, kick, hat, sn = rms_db(x, 3.4, 3.8), rms_db(x, 3.9, 4.3), rms_db(x, 4.9, 5.0), rms_db(x, 5.9, 6.2)
    ck, ch = centroid(x, 3.9, 4.4), centroid(x, 4.87, 4.95)
    ok &= check("drums", quiet < -80 and kick > -40 and hat > -45 and sn > -40 and ck < 400 and ch > 6000,
                f"ch 10: silence {quiet:.0f} dB, KICK {kick:.1f} dB (centroid {ck:.0f} Hz), CL HAT {hat:.1f} dB "
                f"({ch:.0f} Hz), SNARE {sn:.1f} dB")
    # 2. the step editor (LFO, LFO): pad 46 (the top row's 3rd) picks step 3 and is silent; HOME (PLAY): it plays
    x, _ = run(PICK + ["4000:5", "4300:5", "5000:m992e7f", "6000:7", "6500:m992e7f"], 7500, wd)
    st = int.from_bytes(ram(wd, "step_sel"), "little")
    a, b = rms_db(x, 4.9, 5.8), rms_db(x, 6.4, 6.9)
    ok &= check("drums", st == 2 and a < -80 and b > -50,
                f"step editor: pad 46 picked step {st + 1} (3), {a:.0f} dB; on GLO it plays OP HAT {b:.1f} dB")
    # 3. the settings: FX x4 (DRUMS), KNOB1 +2 (KICK TIGHT), PRESETS +2 (MIX), KNOB3 +20 (CHARACTER 36); a restart
    flash = Path(wd) / "flash.bin"
    if flash.exists():
        flash.unlink()
    run(PICK + FX4 + ["4900:e2:2", "5100:e6:2", "5300:e4:20"], 10000, wd, flash)
    x, _ = run(["4000:m99247f"], 5000, wd, flash)
    c = ram(wd, "dcfg", 148)
    ok &= check("drums", c[0] == 2 and c[145] == 36 and c[147] == 0xD6 and rms_db(x, 3.9, 4.3) > -40,
                f"after a restart: KICK's type {c[0]} (2: TIGHT), CHARACTER {c[145]} (36); the kick plays")
    # 4. an older record (24 bytes, VARIA without drums): patch 3 picked, a restart with the drums: patch 3, STANDARD
    old = ROOT / "build/fm1-dock-nodrums.fwsc"
    if old.exists():
        flash.unlink()
        run(PICK + ["4000:e0:2"], 9000, wd, flash, fwsc=str(old.relative_to(ROOT)))
        oldf = flash.read_bytes()
        flash.unlink()                          # (a flash holds its firmware: the new one's, the old settings sector in)
        run(PICK, 3500, wd, flash)
        new = bytearray(flash.read_bytes())
        for at in (0x95000, 0xBA000):           # (firmware/src/dock.c SETTINGS_AT, by board)
            new[at:at + 0x1000] = oldf[at:at + 0x1000]
        flash.write_bytes(bytes(new))
        run(["4000:m99247f"], 5000, wd, flash)
        c, sel = ram(wd, "dcfg", 148), int.from_bytes(ram(wd, "sel"), "little", signed=True)
        ok &= check("drums", sel == 2 and c[0] == 0 and c[145] == 16 and c[144] == 88,
                    f"a 24-byte record: VARIA's patch kept ({sel + 1}: 3), the kit STANDARD (KICK type {c[0]}, "
                    f"CHARACTER {c[145]}, LEVEL {c[144]})")
    return ok


def bank_put(hbk, t0, seq=0):
    """a .hbk's banks written through the DIN jack (BANK_WRITE frames, as tools/dock.py bank-put sends them over USB): the
    script's entries and when the last is in (the module restarts on them: init() loads what is there)"""
    sys.path.insert(0, str(ROOT / "tools"))
    import hbdeploy as hd
    keys, t = [], t0
    for e in hd.hbk_unpack(Path(hbk).read_bytes()):
        for p in hd.bank_write_frames(e["name"], e["idx"], e["data"]):
            f = hd.frame(hd.BANK_WRITE, seq, p)
            seq += 1
            keys.append(f"{int(t)}:m{f.hex()}")
            t += len(f) * hd.BYTE_MS + (2500 if p[:1] == b"E" else 60 if p[:1] == b"B" else 5)
    return keys, t


def tracker_flash(wd):
    """a flash with VARIA and the public set (the songs' parts are its patches)"""
    flash, fw = Path(wd).parent / "emu-check-tracker-set.bin", ROOT / "build/fm1-dock.fwsc"
    if not flash.exists() or flash.stat().st_mtime < fw.stat().st_mtime:   # (a flash holds its firmware: made anew
        if flash.exists():                                                 # with every build)
            flash.unlink()
        subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(ROOT / "modules/varia/sets/varia-public-64.vaz"),
                        "--emu", "--no-note", "--flash", str(flash)], check=True, capture_output=True)
    f = Path(wd) / "flash.bin"
    f.write_bytes(flash.read_bytes())
    return f


FX8 = [f"{t}:2" for t in range(0, 8 * 250, 250)]  # FX x8 from PLAY: MULTI x3, DRUMS x4, the TRACKER


def s_tracker(wd):
    """the tracker (modules/lib/tracker.c) playing VARIA: Lift Off (modules/varia/songs/lift-off.hbk) written into the
    banks (a .hbk, as the page's Presets box or dock.py bank-put), FX x8 to the TRACKER page (on its song view), PLAY:
    its first row sets the parts (program changes: the set's #18 #1 #60 #29, levels 127 120 127 127) and the CLUB kit,
    the parts and the drums sound; REC, a key writes a cell, SAVE: after a restart it is there; a pack sent after keeps
    the song (its banks are not the patches')"""
    ok = True
    f = tracker_flash(wd)
    put, t = bank_put(ROOT / "modules/varia/songs/lift-off.hbk", 3000)
    t0 = int(t) + 3000
    keys = put + [f"{t0 + k}" + e[e.index(":"):] for k, e in ((int(e.split(":")[0]), e) for e in FX8)]
    keys += [f"{t0 + 2800}:12"]                             # PLAY (a song there: the page opens on its song view)
    x, log = run(keys, t0 + 2800 + 24000, wd, f)
    syms = lambda n, k=4: ram(wd, n, k)                    # noqa: E731
    sel = int.from_bytes(syms("sel"), "little", signed=True)
    pl = [int.from_bytes(syms("ploaded", 16)[4 * i:4 * i + 4], "little", signed=True) for i in range(4)]
    st = syms("settings", 24)
    kit = syms("dcfg", 148)
    a = (t0 + 2800) / 1000
    lv = rms_db(x, a + 2, a + 22)

    def hi(t0, t1):                             # the share above 6 kHz (the hats), dB
        S = np.abs(np.fft.rfft(x[int(t0 * SR):int(t1 * SR)])) ** 2
        fr = np.fft.rfftfreq(int(t1 * SR) - int(t0 * SR), 1 / SR)
        return 10 * np.log10(S[fr > 6000].sum() / S.sum() + 1e-12)
    # the drums: none in bars 1..4 (7.5 s at 128 BPM), closed hats from bar 5, the kick and a clap from bar 9 (15 s)
    h0, h1 = hi(a + 1, a + 7), hi(a + 16, a + 22)
    ok &= check("tracker", sel == 26 and pl[1:] == [9, 68, 37] and list(st[18:22]) == [127, 120, 127, 127]
                and kit[145] == 30 and lv > -35 and h1 > h0 + 10,
                f"Lift Off from its .hbk: part 1 patch {sel - 8} (#18), parts 2-4 {[p - 8 for p in pl[1:]]} (#1 #60 #29), "
                f"levels {list(st[18:22])}, kit CHARACTER {kit[145]} (CLUB 30); {lv:.1f} dB; above 6 kHz {h0:.1f} dB "
                f"without drums, {h1:.1f} with (bars 9..12)")
    led = list(ram(wd, "led_lv", 14))           # the buttons' lights: 1 lit, 2 the glow (FX 2, GLO 7, HOME 8, PLAY 12, REC 13)
    ok &= check("tracker", led[12] == 1 and led[7] == 1 and led[13] == 2 and led[2] == 2 and led[8] == 2 and led[9] == 2,
                f"the lights on the TRACKER page playing the song (song view): PLAY {led[12]}, GLO {led[7]} (1 lit), "
                f"REC {led[13]}, FX {led[2]}, HOME {led[8]}, SAVE {led[9]} (2 the glow)")
    import shutil
    shutil.copy(Path(wd) / "audio.wav", Path(wd) / "lift-off.wav")
    # GLO (the pattern), REC, a key (key 7: C4, 60) writes pattern 1 row 1 track 1 (the setup row's cell), SAVE; a restart
    keys = put + [f"{t0 + k}" + e[e.index(":"):] for k, e in ((int(e.split(":")[0]), e) for e in FX8)]
    keys += [f"{t0 + 2300}:7", f"{t0 + 2500}:13", f"{t0 + 2800}:21", f"{t0 + 3000}:21^", f"{t0 + 3400}:9"]
    run(keys, t0 + 6000, wd, f)
    run([], 4000, wd, f)
    c = syms("tr_song", 210)
    ok &= check("tracker", c[200] == 60 and c[:4] == b"VRT1",
                f"REC, key C4 into the first cell, SAVE; after a restart it holds {c[200]} (60)")
    subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(ROOT / "modules/varia/sets/varia-public-64.vaz"),
                    "--emu", "--no-note", "--flash", str(f)], check=True, capture_output=True)
    run([], 4000, wd, f)
    c2 = syms("tr_song", 210)
    ok &= check("tracker", c2[200] == 60 and c2[:4] == b"VRT1", f"after a pack sent: the song kept ({c2[200]})")
    return ok


def s_play_song(wd):
    """PLAY on VARIA's own page plays the song from the top and stops it; from another page it only goes back; no song: it
    does nothing. The TRACKER page opens on the song view, where FX and EDIT change the song's order with REC on only"""
    f = tracker_flash(wd)
    put, t = bank_put(ROOT / "modules/varia/songs/lift-off.hbk", 3000)
    t0, img = int(t) + 3000, f.read_bytes()
    fx8 = [f"{t0 + 250 * i}:2" for i in range(8)]
    tr = t0 + 2300
    d = side_by_side(wd, [("plays", put + [f"{t0}:12"], t0 + 6000, img),
                          ("stops", put + [f"{t0}:12", f"{t0 + 4000}:12"], t0 + 6000, img),
                          ("back", put + [f"{t0}:2", f"{t0 + 500}:12"], t0 + 3000, img),
                          ("none", ["4000:12"], 7000, img),
                          ("over", put + fx8 + [f"{tr}:6", f"{tr + 300}:2"], tr + 1000, img),
                          ("rec", put + fx8 + [f"{tr}:13", f"{tr + 300}:2"], tr + 1000, img)])
    g = {k: (ram(d[k], "tr_run", 1)[0], ram(d[k], "sec", 1)[0], ram(d[k], "t_sv", 1)[0], ram(d[k], "tr_song", 6)[5]) for k in d}
    n = g["plays"][3]                           # the song's places
    return check("playsong", g["plays"][:2] == (1, 0) and g["stops"][:2] == (0, 0) and g["back"][:2] == (0, 0)
                 and g["none"][0] == 0 and g["none"][2] == 0 and g["over"][1] == 10 and g["over"][3] == n
                 and g["rec"][2] == 1 and g["rec"][3] == n + 1,
                 f"(playing, page, song view, places): PLAY {g['plays']}, again {g['stops']}, from MULTI {g['back']}, no song "
                 f"{g['none']}; TRACKER's EDIT, FX {g['over']} (out, the song as it was), with REC on FX {g['rec']} (one more)")


def s_song_stop(wd):
    """a song stopped gives the user's setup back, and the patch changes again (as on a real FM-1: Lift Off played,
    then SELECT did nothing): before the song, PLAY's SELECT +2 (OWN 3) and MULTI's part 2 on patch 6; the song (its
    program changes, levels and the CLUB kit) played 6 s, stopped (PLAY); then FX leaves the TRACKER page (MULTI), HOME
    is PLAY, SELECT +1: OWN 4 loads (its "vz" in the log) and a key sounds"""
    f = tracker_flash(wd)
    put, t = bank_put(ROOT / "modules/varia/songs/lift-off.hbk", 3000)
    t0 = int(t) + 3000
    keys = put + [f"{t0}:e0:2", f"{t0 + 1000}:2", f"{t0 + 1300}:e3:5"]
    keys += [f"{t0 + 1600 + 250 * i}:2" for i in range(7)]                 # on to the TRACKER page
    tp = t0 + 4000
    keys += [f"{tp + 300}:12", f"{tp + 6300}:12"]   # PLAY, 6 s, PLAY (stop)
    keys += [f"{tp + 7600}:2", f"{tp + 8600}:8", f"{tp + 9600}:e0:1", f"{tp + 11000}:21", f"{tp + 12000}:21^"]
    x, log = run(keys, tp + 13000, wd, f)
    sec, sel = ram(wd, "sec")[0], int.from_bytes(ram(wd, "sel"), "little", signed=True)
    st, kit = ram(wd, "settings", 24), ram(wd, "dcfg", 148)
    psel = [int.from_bytes(st[12 + 2 * i:14 + 2 * i], "little", signed=True) for i in range(3)]
    vz_after = [ln for ln in log.splitlines() if " vz " in ln and int(ln.split()[0]) > tp + 9600]
    played = rms_db(x, (tp + 6000) / 1000 - 1, (tp + 6000) / 1000)
    key = rms_db(x, (tp + 11100) / 1000, (tp + 11900) / 1000)
    led = list(ram(wd, "led_lv", 14))
    return check("songstop", led[12] == 1 and led[2] == 2 and led[13] == 0 and sel == 3 and psel == [5, 0, 0] and list(st[18:22]) == [127] * 4 and kit[145] == 16
                 and sec == 0 and len(vz_after) == 1 and played > -50 and key > -45,   # (played: its first bars, one part)
                 f"the song played ({played:.0f} dB), stopped: parts 2-4 back to {psel} ([5, 0, 0]), levels {list(st[18:22])}, "
                 f"kit CHARACTER {kit[145]} (16); FX, HOME: page {sec} (PLAY); SELECT +1: patch {sel + 1} (OWN 4, "
                 f"{len(vz_after)} load), a key {key:.0f} dB; PLAY page lights: PLAY {led[12]}, FX {led[2]}, REC {led[13]}")


def s_mono_multi(wd):
    """a mono patch is its part's, not VARIA's: part 1 Acid Line (the public set's #3: mono, glide) with part 2 Super
    Strings (#15) holding a 3-note chord: every note sounds (4 voices, no "limit 1"), part 1 glides A2 -> A3; then Acid
    Line on part 2 and Saw Bass on part 1: part 2 glides, part 1 plays a chord beside it"""
    ok = True

    def setup(sel, p2):                         # PLAY's SELECT: part 1; MULTI (FX) KNOB2: part 2; HOME: PLAY
        return [f"3000:e0:{sel}", "3600:2", f"3900:e3:{p2}", "4400:8"]

    def glide(x, t):
        """the pitch before the second key, the time it takes from it to the new one (a jump: ~0, a glide: tens of ms;
        4 ms steps, 3 in a row to count), and the new one"""
        lo, hi = f0_ac(x, t - 0.6, t - 0.4), f0_ac(x, t + 0.6, t + 1.0)
        tr = np.arange(t - 0.4, t + 0.4, 0.004)
        f = np.array([f0_ac(x, u, u + 0.015) for u in tr])
        run = lambda m: next((i for i in range(len(m) - 2) if m[i] and m[i + 1] and m[i + 2]), None)   # noqa: E731
        a, b = run(f > lo * 1.15), run(f > hi * 0.95)
        return lo, (tr[b] - tr[a]) * 1000 if a is not None and b is not None else 0.0, hi
    f = tracker_flash(wd)
    # 1. part 1 mono: A2 then A3 legato on channel 1, alone; then part 2's chord with part 1 held
    keys = setup(11, 23) + ["5000:m90" + "2d64", "6000:m90" + "3964", "6100:m80" + "2d00",
                            "7500:m91" + "3c64", "7500:m91" + "4064", "7500:m91" + "4364", "8500:m90" + "3564"]
    x, log = run(keys, 9500, wd, f)
    v1 = ram(wd, "voices_pub")[0]
    lo, ms, hi = glide(x, 6.0)
    lim1 = [ln for ln in log.splitlines() if "varia: limit 00000001" in ln]
    ok &= check("monomulti", v1 >= 4 and not lim1 and hi > lo * 1.8 and ms >= 12,
                f"part 1 Acid Line (mono): {lo:.0f} Hz to {hi:.0f}, gliding {ms:.0f} ms; with "
                f"part 2's chord {v1} voices sounding (4), 'limit 1' in the log {len(lim1)} times")
    # 2. part 2 mono (Acid Line), part 1 Saw Bass: part 2 glides; then part 1's chord beside it
    keys = setup(0, 11) + ["5000:m91" + "2d64", "6000:m91" + "3964", "6100:m81" + "2d00",
                           "7500:m90" + "3064", "7500:m90" + "3464", "7500:m90" + "3764", "8500:m91" + "3564"]
    x, log = run(keys, 9500, wd, f)
    v2 = ram(wd, "voices_pub")[0]
    lo, ms, hi = glide(x, 6.0)
    ok &= check("monomulti", v2 >= 4 and hi > lo * 1.8 and ms >= 12,
                f"part 2 Acid Line (mono): {lo:.0f} Hz to {hi:.0f}, gliding {ms:.0f} ms; with part 1's chord {v2} voices (4)")
    return ok


# ---- the MFX ----------------------------------------------------------------------------------------------------
def mfx_vaps(d):
    """made-up patches (a saw through the ladder, no tone of anyone's): THRU, then each MFX type with its defaults"""
    import make_presets as M
    d.mkdir(parents=True, exist_ok=True)
    for f in d.glob("*.vap"):
        f.unlink()
    base = [{**M.osc("SAW"), **M.vcf("VCF1", 800, 100), **M.amp(0, 500, 1023, 300)}]
    for i, (t, _) in enumerate(M.V.MFX_TYPES):
        (d / f"{i:02d}.vap").write_bytes(M.patch(f"MFX {t}", base, mfx=M.V.mfx_fields(t) if i else None, LEVEL=100))
    return len(M.V.MFX_TYPES)


def mfx_flash(wd, src, fw="build/fm1-dock.fwsc", tag=""):
    """a fresh flash with these patches (a folder or a .vaz) in the banks, for the build fw"""
    flash = Path(wd) / f"set{tag}.bin"
    if flash.exists():
        flash.unlink()
    subprocess.run([sys.executable, str(ROOT / "modules/varia/send.py"), str(src), "--emu", "--no-note", "--flash", str(flash),
                    "--fwsc", str(ROOT / fw)], check=True, capture_output=True)
    return flash


def stereo(wd):
    sr, d = wavfile.read(Path(wd) / "audio.wav")
    return d.astype(np.float64) / 32768


def seg_stats(x, a, b):
    s = x[int(a * SR):int(b * SR)]
    m = s.mean(axis=1)
    hop = 441
    env = np.array([np.sqrt(np.mean(m[i:i + hop] ** 2)) for i in range(0, len(m) - hop, hop)])
    pan = np.array([np.sqrt(np.mean(s[i:i + hop, 0] ** 2)) - np.sqrt(np.mean(s[i:i + hop, 1] ** 2))
                    for i in range(0, len(s) - hop, hop)])
    S = np.abs(np.fft.rfft(m * np.hanning(len(m))))
    f = np.fft.rfftfreq(len(m), 1 / SR)
    return dict(db=10 * np.log10(np.mean(s ** 2) + 1e-12), corr=float(np.corrcoef(s[:, 0], s[:, 1])[0, 1]),
                cen=float((S * f).sum() / S.sum()), mod=float(env.std() / (env.mean() + 1e-12)), pan=float(pan.std()),
                peak=float(np.abs(s).max()))


def s_mfx_old(wd):
    """a patch without an MFX keeps its level: the public set in the banks of this build and of VARIA 0.1
    (build/fm1-dock-base.fwsc), the same keys, a run each (a program change to OWN 6 and the set's #3 #11 #15 #25, a
    chord or a line; then the four parts at once), the mono sums' levels compared, within 0.5 dB. (Sample for sample
    until the oscillators' 4-point step, exact pitch and stereo image replaced 0.1's; the sound itself is judged by
    spectrograms and by ear.)"""
    base = ROOT / "build/fm1-dock-base.fwsc"
    if not base.exists():
        print("skip  mfxold  no build/fm1-dock-base.fwsc (VARIA 0.1: ./build.sh --modules varia --only at be8a324)")
        return True
    cases = []
    for pc, notes in ((5, [60, 64, 67]), (11, [45, 57, 45, 52]), (19, [48, 55, 60, 64]), (23, [48, 55, 60, 64]),
                      (33, [60, 64, 67, 72])):
        k = list(PICK) + [f"3500:mc0{pc:02x}"]
        for j, n in enumerate(notes):
            k += [f"{5000 + 150 * j}:m90{n:02x}64", f"{5000 + 150 * j + 1200}:m80{n:02x}00"]
        cases.append((f"#{pc - 8 if pc > 8 else 'OWN ' + str(pc + 1)}", k, 8000))
    k = list(PICK) + ["3500:mc103", "3500:mc212", "3500:mc31a"]   # parts 2..4: #4 #11 #19 (part 1: OWN 1)
    for ch, n in enumerate((48, 60, 64, 67)):
        k += [f"5000:m9{ch}{n:02x}64", f"6500:m8{ch}{n:02x}00"]
    cases.append(("4 parts", k, 8000))
    flashes = {}
    for fw, tag in ((str(base.relative_to(ROOT)), "base"), ("build/fm1-dock.fwsc", "new")):
        flashes[tag] = mfx_flash(wd, ROOT / "modules/varia/sets/varia-public-64.vaz", fw, tag)
    old = subprocess.run(["git", "-C", str(ROOT), "show", "be8a324:modules/varia/sets/varia-public-56.vaz"],
                         capture_output=True).stdout      # (VARIA 0.1's public set, from the history)
    new = (ROOT / "modules/varia/sets/varia-public-64.vaz").read_bytes()
    ok = check("mfxold", len(old) > 4 and new[:len(old)] == old,
               f"the public set's first 56 records are VARIA 0.1's, byte for byte ({len(old)} of {len(new)} bytes)")
    exact, msg = 0, []
    for name, keys, ms in cases:
        xs = []
        for fw, tag in ((str(base.relative_to(ROOT)), "base"), ("build/fm1-dock.fwsc", "new")):
            f = Path(wd) / "flash.bin"
            f.write_bytes(flashes[tag].read_bytes())
            run(keys, ms, wd, f, fwsc=fw)
            xs.append(stereo(wd))
        a, b = xs
        n = min(len(a), len(b))
        d = np.abs(a[:n] - b[:n]).max() * 32768
        lv = rms_db(a.mean(axis=1), 4.9, 7.5)
        dl = abs(lv - rms_db(b.mean(axis=1), 4.9, 7.5))
        exact += d == 0
        ok &= lv > -60 and dl < 0.5
        msg.append(f"{name} {'=' if d == 0 else f'{d:.0f} LSB, {dl:.2f} dB'}")
    return check("mfxold", ok, f"VARIA 0.1 against this build, the public set: the levels within 0.5 dB, {exact} of {len(cases)} sample for sample "
                 f"({', '.join(msg)})")


def s_width(wd):
    """MIX's WIDTH (CC 93): a chord on the set's Warm Pad (#11: two detuned saws) and Saw Anthem (#18: SuperSAW), at 0
    in the middle (left = right), at 127 wide, the mono sum's level the same; a low note stays in the middle"""
    ok = True
    f = mfx_flash(wd, ROOT / "modules/varia/sets/varia-public-64.vaz")
    img = f.read_bytes()
    for pc, name in ((19, "Warm Pad"), (26, "Saw Anthem")):
        r = {}
        for w, notes in ((0, (48, 55, 60, 64)), (127, (48, 55, 60, 64)), (128, (28,))):
            f.write_bytes(img)
            run(list(PICK) + [f"3500:mc0{pc:02x}", f"4500:mb05d{min(w, 127):02x}"]
                + [f"5000:m90{n:02x}64" for n in notes], 7500, wd, f)
            x = stereo(wd)[int(5.5 * SR):int(7.4 * SR)]
            m, s = x.mean(axis=1), (x[:, 0] - x[:, 1]) / 2
            r[w] = [10 * np.log10(np.mean(v ** 2) + 1e-12) for v in (m, s)]
        ok &= check("width", r[0][0] > -60 and r[0][1] < -90 and -14 < r[127][1] - r[127][0] < 0
                    and abs(r[127][0] - r[0][0]) < 0.5 and r[128][1] < -90,
                    f"{name}: WIDTH 0 side {r[0][1]:.0f} dB; 127 side {r[127][1] - r[127][0]:+.1f} dB of the middle, the mono "
                    f"sum {r[127][0] - r[0][0]:+.2f} dB; E1's side {r[128][1]:.0f} dB")
    return ok


def s_mfx_types(wd):
    """each MFX type changes the sound of the same saw chord (made-up patches: THRU, then each type with its defaults,
    picked by program change): its level, brightness, stereo, wobble or panning moves against THRU; nothing clips or
    goes silent; then four parts at once, each with another effect: all sound, no overrun"""
    d = Path(wd) / "types"
    nt = mfx_vaps(d)
    f = Path(wd) / "flash.bin"
    f.write_bytes(mfx_flash(wd, d).read_bytes())
    keys, t, seg = list(PICK), 3500, []
    for i in range(nt):
        keys.append(f"{t}:mc0{9 + i:02x}")
        t += 500
        keys += [f"{t}:m90{n:02x}64" for n in (48, 52, 55)] + [f"{t + 1800}:m80{n:02x}00" for n in (48, 52, 55)]
        seg.append((t + 300) / 1000)
        t += 2400
    keys += [f"{t}:mc0{9 + 2:02x}", f"{t}:mc1{9 + 3:02x}", f"{t}:mc2{9 + 5:02x}", f"{t}:mc3{9 + 4:02x}"]
    t4 = t + 1500
    keys += [f"{t4}:m9{ch}{n:02x}64" for ch in range(4) for n in (48 + 7 * ch, 52 + 7 * ch)]
    keys += [f"{t4 + 2000}:m8{ch}{n:02x}00" for ch in range(4) for n in (48 + 7 * ch, 52 + 7 * ch)]
    _, log = run(keys, t4 + 3000, wd, f)
    x = stereo(wd)
    st = [seg_stats(x, a, a + 1.4) for a in seg]
    th, ok, msg = st[0], True, []
    import make_presets as M
    for i in range(1, nt):
        s = st[i]
        moved = {"level": abs(s["db"] - th["db"]) > 1.0, "tone": abs(s["cen"] / th["cen"] - 1) > 0.08,
                 "stereo": th["corr"] - s["corr"] > 0.1, "wobble": s["mod"] > th["mod"] * 1.5 + 0.02,
                 "pan": s["pan"] > th["pan"] + 0.01}
        good = any(moved.values()) and s["peak"] < 0.99 and s["db"] > th["db"] - 10
        ok &= good
        msg.append(f"{M.V.MFX_TYPES[i][0]} {'+'.join(k for k, v in moved.items() if v) or 'NOTHING'}")
    ok = check("mfxtypes", ok, "; ".join(msg))
    four = seg_stats(x, t4 / 1000 + 0.4, t4 / 1000 + 1.8)
    over = int(re.search(r"(\d+) overruns", log).group(1))
    v = ram(wd, "voices_pub")[0]
    return check("mfxtypes", ok and four["db"] > -40 and over == 0 and four["peak"] < 0.99,
                 f"four parts at once (PHASER, CHORUS, FLANGER, ENSEMBLE): {four['db']:.1f} dB, peak {four['peak']:.2f}, "
                 f"{v} voices at the end, {over} overruns") and ok


LCD = (370, 42)                                 # fm1-live's panel: the screen's pixel (x, y) at LCD + 2 (x, y)


def frames_blank(fdir, t0, t1, step):
    """the film's frames from t0 to t1 ms: how many show the MFX page's head (rows 24..63), its picture (64..159) or its
    four values (168..215) blank, of how many"""
    from PIL import Image
    bad, n = 0, 0
    for k in range(t0 // step, t1 // step):
        f = Path(fdir) / f"{k:06d}.ppm"
        if not f.exists():
            continue
        a = np.asarray(Image.open(f).convert("L"))
        n += 1
        for y0, y1 in ((24, 64), (64, 160), (168, 216)):
            box = a[LCD[1] + 2 * y0:LCD[1] + 2 * y1, LCD[0]:LCD[0] + 480]
            if (box > 40).sum() < 20:
                bad += 1
                break
    return bad, n


def s_mfx_page(wd):
    """GLO held 0.6 s: the MFX page; on a held note KNOB1 +3 (CHORUS): the sound goes wide; KNOB2 and KNOB3 turned 20
    times while the screen is filmed every 5 ms: no frame with the page's head, picture or values blank; SAVE, SAVE
    (a new patch): after a restart it plays with its chorus. Then the SMK-37: GLOBE held, fader 1 (PAGE) up from the
    bottom: the type follows it"""
    ok = True
    import shutil
    flash = Path(wd) / "flash.bin"
    if flash.exists():
        flash.unlink()
    turns = [f"{6000 + 60 * k}:e{3 + k % 2}:{1 if k < 10 else -1}" for k in range(20)]
    keys = PICK + ["4000:m903064", "4400:7", "5100:7^", "5500:e2:3"] + turns + ["8000:m803000", "8500:9", "9000:9"]
    fdir = Path(wd) / "film"
    shutil.rmtree(fdir, ignore_errors=True)
    os.environ["FM1_BENCH_FRAMES"] = f"{fdir},5"
    try:
        run(keys, 12000, wd, flash)
    finally:
        del os.environ["FM1_BENCH_FRAMES"]
    x = stereo(wd)
    a, b = seg_stats(x, 4.5, 5.3), seg_stats(x, 6.0, 7.5)
    log = (Path(wd) / "log.txt").read_text()
    pg_glo = int.from_bytes(ram(wd, "pg", 4 * 7)[24:28], "little")
    cur = ram(wd, "cur", 1552)
    typ = int.from_bytes(cur[1536:1538], "little")
    bad, n = frames_blank(fdir, 5600, 7400, 5)
    shutil.copy(Path(wd) / "panel.png", Path(wd) / "mfx-page.png")
    ok &= check("mfxpage", pg_glo == 4 and typ == 3 and a["corr"] > 0.99 and b["corr"] < 0.9,
                f"GLO held: GLO's page {pg_glo + 1} (5: MFX), type {typ} (3: CHORUS); "
                f"left / right correlation {a['corr']:.2f} -> {b['corr']:.2f} (screen: {wd}/mfx-page.png)")
    ok &= check("mfxpage", n > 300 and bad == 0, f"{n} frames filmed while KNOB2 / KNOB3 turned 20 times: {bad} with a blank part")
    x2, _ = run(["4000:m903064", "5500:m803000"], 6500, wd, flash)
    s2 = seg_stats(stereo(wd), 4.3, 5.4)
    typ2 = int.from_bytes(ram(wd, "cur", 1552)[1536:1538], "little")
    ok &= check("mfxpage", "varia: saved" in log and typ2 == 3 and s2["corr"] < 0.9,
                f"saved; after a restart the patch plays with its MFX (type {typ2}, correlation {s2['corr']:.2f})")
    smk = SPICK + ["3400:globe", "4200:globe^", "4600:a16:300", "4900:a16:0", "5200:a16:600"]   # (soft takeover: down
    # across the type's 0, then up)
    run(smk, 6000, wd, fwsc=SMK)
    cur = ram(wd, "cur", 1552)
    typ3 = int.from_bytes(cur[1536:1538], "little")
    sec = ram(wd, "sec")[0]
    shutil.copy(Path(wd) / "panel.png", Path(wd) / "mfx-smk.png")
    pg3 = int.from_bytes(ram(wd, "pg", 4 * 7)[24:28], "little")
    ok &= check("mfxpage", sec == 6 and pg3 == 4 and 3 <= typ3 <= 7,
                f"SMK-37: GLOBE held, section {sec} (6: GLO) page {pg3 + 1} (5: MFX); fader 1 down across the type, then "
                f"moved up: type {typ3} "
                f"(screen: {wd}/mfx-smk.png)")
    return ok


def saw_flash(wd, name, common, fw="build/fm1-dock.fwsc", partial={}):
    """a flash with VARIA and one more patch (the 10th, program 9): a plain saw, sharp at both ends, `common` and
    `partial` over it"""
    import struct
    import vapatch as V
    import vapz as Z
    NC = len(V.COMMON)
    vals = list(Z.DEFAULT)
    for k, v in {"UNISON_SW": 0, "ANALOG_FEEL": 0, "LEVEL": 110, **common}.items():
        vals[V.COMMON.index(k)] = v
    for i in range(4):
        vals[NC + i * len(V.PARTIAL)] = 0
    for k, v in {**dict(INCL=1, OSC_KIND=0, VA_FORM=0, PW=64, LEVEL=127, FMODE=0, SVF_TYPE=1, CUTOFF=1023, RESO=0, ADSR=1,
                        AENV_T1=0, AENV_T3=0, AENV_T4=0, AENV_L1=1023, AENV_L2=1023, AENV_L3=1023, FENV_DEPTH=0,
                        PIT_RND=0, OSC_ATT=255, WAV_GAIN=2), **partial}.items():
        vals[NC + V.PARTIAL.index(k)] = v
    vap = Path(wd) / f"{name}.vap"
    vap.write_bytes(V.MAGIC + name.upper().ljust(16).encode() + struct.pack(f"<{len(vals)}h", *vals))
    return mfx_flash(wd, vap, fw, "-" + name)


def side_by_side(wd, jobs):
    """several runs at once, each (tag, keys, ms, flash image) in its own folder: {tag: that folder}"""
    from concurrent.futures import ThreadPoolExecutor

    def one(j):
        d = Path(wd) / j[0]
        d.mkdir(parents=True, exist_ok=True)
        fl = d / "flash.bin"
        fl.unlink(missing_ok=True)              # (no image: a flash as the firmware makes it)
        if j[3]:
            fl.write_bytes(j[3])
        run(j[1], j[2], d, fl)
        return j[0], d
    with ThreadPoolExecutor(3) as ex:
        return dict(ex.map(one, jobs))


def s_delay(wd):
    """the shared delay in time: a 30 ms note (CC 94 the send), CC 85 the time, CC 86 the feedback: the echoes left at 1,
    3, 5, 7 times the delay's and right at 2, 4, 6, 8, none early (each repeat came 6 ms sooner than the one before);
    at 60 BPM (GLO's TEMPO) 1/4 is too long for its line: it plays 1/8 (it was cut off at 557 ms)"""
    ok, img, jobs = True, saw_flash(wd, "delay", {}).read_bytes(), []
    cases = {"a": (120, 72, 0.25), "b": (120, 120, 0.5), "c": (60, 120, 0.5)}
    for tag, (bpm, cc, _) in cases.items():
        k = ["2500:e0:-1"] + ([f"{3200 + 100 * i}:7" for i in range(4)] + [f"3900:e2:{bpm - 120}"] if bpm != 120 else [])
        jobs.append((tag, k + ["4200:mb05e7f", f"4210:mb055{cc:02x}", "4220:mb0566e", "5000:m904864", "5030:m804800"], 9300, img))
    dirs = side_by_side(wd, jobs)
    for tag, (bpm, cc, T) in cases.items():
        x = stereo(dirs[tag])
        env = np.abs(x)
        on = int(4.4 * SR) + int(np.argmax(env[int(4.4 * SR):, 0] > 0.02))
        tempo = int.from_bytes(ram(dirs[tag], "settings", 8)[4:], "little")
        dry = int(np.argmax(np.convolve(env[on - 1300:on + 2600, 0], np.ones(1300) / 1300, "valid"))) - 1300
        err = []
        for n in range(1, 9):                   # the note's outline found again near where its echo should be
            c = 0 if n & 1 else 1
            w = int(0.08 * SR)
            a = on + int(n * T * SR) - w
            seg = env[a:a + 2 * w + 1300, c]
            sm = np.convolve(seg, np.ones(1300) / 1300, "valid")
            err.append((int(np.argmax(sm)) - w - dry) / SR * 1000 if seg.max() > 0.002 else 99.0)
        ok &= check("delay", tempo == bpm and max(abs(e) for e in err) < 2.5,
                    f"{tempo} BPM, {'1/8' if cc == 72 else '1/4'}: 8 echoes {T * 1000:.0f} ms apart, off by "
                    f"{[round(e, 1) for e in err]} ms")
    return ok


def s_uni_lean(wd):
    """a unison of 3..8 stacks at WIDTH 127 is as loud left as right (4, 6 and 8 leaned left), and wide"""
    ok, r = True, []
    dirs = side_by_side(wd, [(str(n), ["2500:e0:-1", "3300:mb05d7f", "3500:m903c64"], 9500, saw_flash(
        wd, f"uni{n}", {"UNISON_SW": 1, "UNISON_SIZE": n, "UNISON_DETN": 60}).read_bytes()) for n in range(3, 9)])
    for n in range(3, 9):
        x = stereo(dirs[str(n)])[int(3.7 * SR):int(9.4 * SR)]
        L, R = (10 * np.log10(np.mean(x[:, c] ** 2) + 1e-12) for c in (0, 1))
        side = 10 * np.log10(np.mean(((x[:, 0] - x[:, 1]) / 2) ** 2) + 1e-12)
        r.append(f"{n}: {L - R:+.1f}")
        ok &= L > -50 and abs(L - R) < 1.2 and side > -60
    return check("unilean", ok, f"left against right, dB, by stacks: {', '.join(r)}")


def s_split_edit(wd):
    """an edit heard on a held note whose voice both cores share (a unison of 4): EDIT's COARSE +12, an octave up"""
    f = Path(wd) / "flash.bin"
    f.write_bytes(saw_flash(wd, "split", {"UNISON_SW": 1, "UNISON_SIZE": 4, "UNISON_DETN": 30}).read_bytes())
    x, _ = run(["2500:e0:-1", "4500:m903064", "5500:6", "5600:e6:1", "6500:e3:12"], 8500, wd, f)
    a, b = pitch(x, 5.5, 6.1), pitch(x, 7.2, 8.2)
    return check("splitedit", abs(b / a - 2) < 0.05 and ram(wd, "vsplit", 1)[0] == 1,
                 f"{a:.0f} -> {b:.0f} Hz after COARSE +12 on a held unison note (on both cores)")


MIX0 = bytes([0] * 16 + [7, 40, 80, 100, 80, 50, 100, 0] + [90] * 4)


def s_mix_keep(wd):
    """the user's own mix comes back after a song: Wide Open (its first rows set WIDTH, sends, duck, delay, reverb and the
    kit), 6 s, stopped, started and stopped again: the mix and the kit as they were, byte for byte"""
    f = tracker_flash(wd)
    put, t = bank_put(ROOT / "modules/varia/songs/wide-open.hbk", 3000)
    t0 = int(t) + 3000
    pre = put + [f"{t0 + k}" + e[e.index(":"):] for k, e in ((int(e.split(":")[0]), e) for e in FX8)]
    img, p = f.read_bytes(), [f"{t0 + 2800}:12"]
    d = side_by_side(wd, [("before", pre, t0 + 3500, img), ("song", pre + p, t0 + 7000, img),
                          ("after", pre + p + [f"{t0 + 8800}:12", f"{t0 + 9400}:12", f"{t0 + 12000}:12"], t0 + 13500, img)])
    m0, m1, m2 = (ram(d[k], "mix", 28) for k in ("before", "song", "after"))
    k0, k2 = (ram(d[k], "dcfg", 148) for k in ("before", "after"))
    return check("mixkeep", m0 == MIX0 and m1 != m0 and m2 == m0 and k2 == k0,
                 f"the song's own mix while it plays {list(m1)}; stopped: "
                 f"{'as before' if m2 == m0 else list(m2)}, the kit {'as before' if k2 == k0 else 'CHANGED'}")


def s_mix_ch10(wd):
    """the mix's CCs on channel 10 are the drums': CC 91 the kit's reverb send, CC 14 + 21 an instrument's TUNE; part 1's
    pan, sends, WIDTH and level stay"""
    run(PICK + ["3500:mb95b28", "3520:mb95d05", "3540:mb95e30", "3560:mb95f30", "3580:mb90a10", "3600:mb90720",
                "3620:mb90e02", "3640:mb91550", "3700:mb15b11"], 5000, wd)
    m, st, kit = ram(wd, "mix", 28), ram(wd, "settings", 24), ram(wd, "dcfg", 148)
    want = bytearray(MIX0)
    want[23], want[9] = 0x28, 0x11              # (the kit's send; and channel 2's own CC 91)
    return check("mixch10", m == bytes(want) and st[18] == 127 and kit[2 * 9 + 1] == 0x50,
                 f"the kit's reverb send {m[23]} (40), instrument 3's TUNE {kit[19]} (80); part 1: pan {m[0]}, sends {m[4]} "
                 f"{m[8]}, duck {m[12]}, WIDTH {m[24]} (90), level {st[18]} (127); channel 2's send {m[9]} (17)")


def tracker_mid(wd, name, rows, bpm, notes, swing=50, edit=None):
    """a song of our own: notes [(row, channel 1..16, note, velocity, rows long)], as a .hbk (midi2hbk.py, a one-row setup
    first); edit: a function on the song's bytes as tracker.h lays them out"""
    import struct
    ev = []
    for r, ch, n, v, d in notes:
        ev += [(r * 120, 1, bytes([0x90 | ch - 1, n, v])), (r * 120 + int(d * 120) - 10, 0, bytes([0x80 | ch - 1, n, 0]))]
    trk, t = b"\x00\xff\x51\x03" + round(60e6 / bpm).to_bytes(3, "big"), 0
    for at, _, m in sorted(ev) + [(rows * 120, 2, b"\xff\x2f\x00")]:
        d, t = at - t, at
        trk += (bytes([0x80 | d >> 7, d & 127]) if d > 127 else bytes([d])) + m
    mid, hbk = Path(wd) / f"{name}.mid", Path(wd) / f"{name}.hbk"
    mid.write_bytes(b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480) + b"MTrk" + struct.pack(">I", len(trk)) + trk)
    r = subprocess.run([sys.executable, str(ROOT / "tools/midi2hbk.py"), str(mid), "-o", str(hbk), "--module", "VARIA", "--layout",
                        "varia", "--pc", "9,9,9,9,1", "--swing", str(swing), "--no-repeat"], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)
    if edit:
        sys.path.insert(0, str(ROOT / "tools"))
        import hbdeploy as hd
        es = hd.hbk_unpack(hbk.read_bytes())
        z = b"".join(bytes(e["data"]) for e in es)
        song, i = bytearray(), 8
        while i < len(z):
            song += z[i:i + 1] if z[i] else bytes(z[i + 1])
            i += 1 if z[i] else 2
        edit(song)
        out, i = bytearray(z[:8]), 0
        while i < len(song):
            j = i
            while j < len(song) and not song[j] and j - i < 255:
                j += 1
            out += bytes([0, j - i]) if j > i else song[i:i + 1]
            i = max(j, i + 1)
        assert len(out) <= 8176
        return [{**es[0], "data": bytes(out)}]
    return hbk


def bank_keys(src, t0):
    """bank_put, of a .hbk or of tracker_mid's edited banks"""
    if not isinstance(src, list):
        return bank_put(src, t0)
    import hbdeploy as hd
    keys, t = [], t0
    for e in src:
        for q, p in enumerate(hd.bank_write_frames(e["name"], e["idx"], e["data"])):
            f = hd.frame(hd.BANK_WRITE, q, p)
            keys.append(f"{int(t)}:m{f.hex()}")
            t += len(f) * hd.BYTE_MS + (2500 if p[:1] == b"E" else 60 if p[:1] == b"B" else 5)
    return keys, t


def song_view(put, t):
    """the script on to the TRACKER page and its song view; the time from which PLAY may come"""
    t0 = int(t) + 3000
    return put + [f"{t0 + 250 * i}:2" for i in range(8)], t0 + 2800


def s_swing_clk(wd):
    """by MIDI clock: a hit on every row, swing 67. The song's setup (a first pattern with only FX) takes no time: the
    first hit is on the clock's Start, even rows on its 16ths, odd ones 2 clocks late. A first pattern of one row with a
    note is no setup: it is played, and after it (an odd length) the rows are still in their place"""
    f = tracker_flash(wd)
    hits = [(r, 10, 37, 110, .5) for r in range(64)]

    def note_in(song):                          # the first cell of the drums' track: a kick
        song[200 + 4 * 8] = 36
    jobs, ref_t = [], {}
    for tag, ed in (("setup", None), ("odd", note_in)):
        put, t = bank_keys(tracker_mid(wd, tag, 64, 120, hits, 67, ed), 3000)
        keys, t = song_view(put, t)
        c0 = t + 3000
        keys += [f"{t}:12", f"{t + 500}:12", f"{c0 - 1000}:m992564"]   # (the song played once: Start plays it; a hit by hand:
        keys += [f"{c0 - 10}:mfa"] + [f"{c0 + 25 * k}:mf8" for k in range(-20, 200)]   # where a time is in the sound)
        jobs.append((tag, keys, c0 + 5200, f.read_bytes()))
        ref_t[tag] = c0 / 1000 - 1.0
    ok, dirs = True, side_by_side(wd, jobs)
    for tag, want in (("setup", {0, 8}), ("odd", {6, 2})):
        x, at = stereo(dirs[tag]).mean(axis=1), ref_t[tag]
        ref = onsets(x, at - 0.45, at + 0.25)
        on = (onsets(x, at + 0.8, at + 6.0) - (ref[0] if len(ref) else 0) - 1.0) / 0.025   # in clocks from the first F8
        on = on[(on > (-1 if tag == "setup" else 4)) & (on < 180)]
        n = {int(p): int((np.round(on) % 12 == p).sum()) for p in np.unique(np.round(on) % 12)}
        ok &= check("swingclk", len(ref) == 1 and len(on) >= 20 and set(n) == want and (tag == "odd" or abs(on.min()) < .5),
                    f"{'a setup first' if tag == 'setup' else 'a one-row pattern with a note first'}: {len(on)} hits, the first "
                    f"{on.min():.1f} clocks after Start; their clocks in a row pair: {n} ({sorted(want)})")
    return ok


def s_song_time(wd):
    """the tracker's own clock: a song at 72 BPM with swing 67 keeps 72 BPM (it was 0.3 % slow: 40 ms in 13 s); one going
    round has no gap: 32 rows at 120 BPM, the setup before them only the first time"""
    f, jobs, at = tracker_flash(wd), [], {}
    for tag, bpm, rows, sw in (("swing", 72, 64, 67), ("round", 120, 32, 50)):
        put, t = bank_put(tracker_mid(wd, tag, rows, bpm, [(r, 10, 37, 110, .5) for r in range(0, rows, 2)], sw), 3000)
        keys, t = song_view(put, t)
        jobs.append((tag, keys + [f"{t}:12"], t + (13600 if tag == "swing" else 9500), f.read_bytes()))
        at[tag] = t / 1000
    d = side_by_side(wd, jobs)
    r = {}
    for tag, step in (("swing", 60 / 72 / 2), ("round", .25)):
        o = np.sort(onsets(stereo(d[tag]).mean(axis=1), at[tag] - .3, at[tag] + 13.5))
        r[tag] = (len(o), (o[-1] - o[0] - round((o[-1] - o[0]) / step) * step) * 1000, np.abs(np.diff(o) - step).max() * 1000)
    a, b = r["swing"], r["round"]
    return check("songtime", a[0] >= 30 and abs(a[1]) < 8 and b[0] >= 34 and b[2] < 8,
                 f"swing 67 at 72 BPM: {a[0]} beats, the last {a[1]:+.0f} ms off; a song of 2 bars going round: {b[0]} hits, "
                 f"none more than {b[2]:.0f} ms off its place")


def s_mix_hand(wd):
    """what the user changes in the mix while a song plays is theirs: Wide Open playing, FX held (the PANS page), KNOB1
    turned (part 1's pan), a CC 91 on channel 2: the song stopped, both are there, the rest as before the song. And what
    is saved while it plays is the user's setup, not the song's (its mix, parts, levels, kit)"""
    f = tracker_flash(wd)
    put, t = bank_put(ROOT / "modules/varia/songs/wide-open.hbk", 3000)
    keys, t = song_view(put, t)
    keys = [k + "" for k in press(keys)]        # (let go here: FX is held below, and press() then leaves FX alone)
    keys += [f"{t}:12", f"{t + 50}:12^", f"{t + 3500}:mb15b11", f"{t + 3600}:8", f"{t + 3650}:8^",
             f"{t + 4000}:2", f"{t + 4800}:2^", f"{t + 5100}:e2:-9"]
    img = f.read_bytes()
    d = side_by_side(wd, [("play", keys, t + 7000, img),
                          ("stop", keys + [f"{t + 7000}:mfc"], t + 9000, img)])
    live, rec, m = ram(d["play"], "mix", 28), ram(d["play"], "srec", 200), ram(d["stop"], "mix", 28)
    pan = m[0] - 256 if m[0] > 127 else m[0]
    want = bytearray(MIX0)
    want[0], want[9] = m[0], 0x11
    psel = [int.from_bytes(rec[12 + 2 * i:14 + 2 * i], "little", signed=True) for i in range(3)]
    ok = check("mixhand", m == bytes(want) and pan < 0, f"stopped: part 1's pan {pan} (turned left), channel 2's send {m[9]} (17), the "
               f"rest {'as before' if m == bytes(want) else list(m)}")
    want[0] = rec[172]
    return ok & check("mixhand", live != rec[172:] and rec[172:] == bytes(want) and list(rec[18:22]) == [127] * 4 and psel == [0, 0, 0]
                      and rec[24 + 145] == 16, f"saved while it plays: the mix {'the user\'s' if rec[172:] == bytes(want) else list(rec[172:])}"
                      f", parts 2-4 {psel}, levels {list(rec[18:22])}, kit CHARACTER {rec[24 + 145]} (16)")


def s_mix_clock(wd):
    """the delay follows a MIDI clock: GLO's TEMPO 120, a clock at 100 BPM: echoes of 1/8 are 300 ms apart (250 before)"""
    f = saw_flash(wd, "mixclock", {})
    keys = ["2500:e0:-1"] + [f"{3000 + 25 * k}:mf8" for k in range(360)]
    keys += ["4201:mb05e7f", "4211:mb05548", "4221:mb0566e", "9001:m904864", "9031:m804800"]
    run(keys, 11900, wd, f)
    x = np.abs(stereo(wd))
    on = int(8.4 * SR) + int(np.argmax(x[int(8.4 * SR):, 0] > 0.02))
    e = [int(np.argmax(np.convolve(x[on + int((n * .3 - .08) * SR):on + int((n * .3 + .12) * SR), 0 if n & 1 else 1],
                                   np.ones(1300) / 1300, "valid"))) / SR * 1000 for n in range(1, 7)]
    d = np.diff(e)
    lv = [float(x[on + int((n * .3 - .02) * SR):on + int((n * .3 + .05) * SR), 0 if n & 1 else 1].max()) for n in range(1, 7)]
    return check("mixclock", min(lv) > .01 and np.abs(d).max() < 3 and abs(e[0] - 80) < 8,
                 f"6 echoes at 300 ms, their steps off by {[round(float(v), 1) for v in d]} ms")


def s_mix_tail(wd):
    """the reverb rings on while another patch loads: a note into the reverb, let go, SELECT: no hole in the tail"""
    f = saw_flash(wd, "mixtail", {})
    run(["2500:e0:-1", "3500:mb05b7f", "3510:mb0577f", "5000:m903c64", "5600:m803c00", "6200:e0:1"], 7600, wd, f)
    x = stereo(wd).mean(axis=1)
    lv = np.array([rms_db(x, t, t + .005) for t in np.arange(5.9, 6.6, .001)])
    dip = max(np.median(lv[max(0, i - 30):i + 31]) - lv[i] for i in range(len(lv)))
    return check("mixtail", lv[0] > -60 and dip < DIP, f"the tail from {lv[0]:.0f} dB while the patch changes: no 5 ms of it more "
                 f"than {dip:.1f} dB under what is around ({DIP})")


DIP = 6


def s_image(wd):
    """the image where it belongs: a mono legato SuperSAW from C5 down to C1 is as mono as C1 struck alone, and C1 to C5
    as wide as C5; a SuperSAW with its EQ on spreads as one without; one above 11 kHz has no more dirt under it than below"""
    ss = {"OSC_KIND": 1, "SSAW_DETUNE": 60}
    leg = saw_flash(wd, "leg", {"MONO": 1, "LEGATO": 1}, partial=ss).read_bytes()
    eq = saw_flash(wd, "eq", {}, partial={**ss, "EQ_SW": 1, "EQ_LO_GAIN": 60, "EQ_LO_FREQ": 400}).read_bytes()
    hi = saw_flash(wd, "hi", {}, partial={**ss, "PIT_CRS": 24}).read_bytes()
    p = ["2500:e0:-1", "3300:mb05d7f"]
    d = side_by_side(wd, [("down", p + ["3500:m904864", "4500:m901864"], 6500, leg), ("low", p + ["4500:m901864"], 6500, leg),
                          ("up", p + ["3500:m901864", "4500:m904864"], 6500, leg), ("high", p + ["4500:m904864"], 6500, leg),
                          ("eq", p + ["4500:m904864"], 6500, eq), ("alias", p + ["4500:m906764"], 6500, hi)])

    def side(k):
        x = stereo(d[k])[int(4.6 * SR):int(6.4 * SR)]
        return 10 * np.log10(np.mean((x[:, 0] - x[:, 1]) ** 2) / np.mean((x[:, 0] + x[:, 1]) ** 2) + 1e-12)
    v = {k: side(k) for k in ("down", "low", "up", "high", "eq")}
    ok = check("image", v["down"] < -50 and v["low"] < -50 and abs(v["up"] - v["high"]) < 2 and v["high"] > -20,
               f"side against middle, dB: C1 alone {v['low']:.0f}, legato from C5 {v['down']:.0f}; C5 alone {v['high']:.0f}, legato "
               f"from C1 {v['up']:.0f}")
    ok &= check("image", v["eq"] > -20, f"a SuperSAW with its EQ on: its side {v['eq']:.0f} dB")
    x = stereo(d["alias"]).mean(axis=1)[int(4.6 * SR):int(6.4 * SR)]
    S = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    fr = np.fft.rfftfreq(len(x), 1 / SR)
    a = 10 * np.log10(S[fr < 10000].sum() / S[fr > 11000].sum())
    return ok & check("image", a < IMG_ALIAS, f"a SuperSAW on 12.5 kHz: what is under 10 kHz {a:.0f} dB of it ({IMG_ALIAS})")


IMG_ALIAS = -20


def s_kit_rest(wd):
    """the kit's compressor lets go in silence: a kick 2 s after a rim shot hits as hard as one on a rested kit"""
    p = PICK + ["3500:mb91d40"]                 # (CHARACTER 64)
    d = side_by_side(wd, [("rim", p + ["4000:m99257f", "6000:m99247f"], 7000, b""), ("rest", p + ["6000:m99247f"], 7000, b"")])
    pk = {}
    for k in d:
        x = stereo(d[k]).mean(axis=1)[int(5.4 * SR):]
        on = int(np.argmax(np.abs(x) > .01))
        pk[k] = float(np.sqrt(np.mean(x[on:on + 220] ** 2)))
    r = 20 * np.log10(pk["rim"] / pk["rest"])
    return check("kitrest", pk["rest"] > .02 and abs(r) < .15, f"the kick's first 5 ms after a rim and 2 s: {r:+.2f} dB of a rested kit's")


SCEN = {"tracker": s_tracker, "monomulti": s_mono_multi, "songstop": s_song_stop, "playsong": s_play_song, "drums": s_drums, "drumsui": s_drums_ui, "cutoff": s_cutoff, "mute": s_mute, "form": s_form, "tempo": s_tempo, "mono": s_mono, "save": s_save,
        "mtxvel": s_mtx_vel, "mtxlfo": s_mtx_lfo, "mtxmod": s_mtx_mod, "mtxsave": s_mtx_save,
        "fadpage": s_fad_page, "fadperf": s_fad_perf, "fadmix": s_fad_mix, "xbtn": s_xbtn,
        "arptime": s_arp_time, "arpmode": s_arp_modes, "arpswing": s_arp_swing, "arpclock": s_arp_clock,
        "arpsave": s_arp_save, "arpquant": s_arp_quant, "packs": s_packs, "multi": s_multi,
        "keys": s_keys, "mfxold": s_mfx_old, "width": s_width, "mfxtypes": s_mfx_types, "mfxpage": s_mfx_page,
        "delay": s_delay, "unilean": s_uni_lean, "splitedit": s_split_edit, "mixkeep": s_mix_keep, "mixch10": s_mix_ch10,
        "swingclk": s_swing_clk, "songtime": s_song_time, "mixhand": s_mix_hand, "mixclock": s_mix_clock,
        "mixtail": s_mix_tail, "image": s_image, "kitrest": s_kit_rest}


def main():
    names = sys.argv[1:] or [n for n in SCEN if n != "arpquant"]
    ok = True
    for n in names:
        wd = ROOT / "build" / f"emu-check-{n}"
        wd.mkdir(parents=True, exist_ok=True)
        ok &= SCEN[n](wd)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
