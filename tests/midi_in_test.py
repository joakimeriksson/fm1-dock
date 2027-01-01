#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The host's MIDI in while a module draws (input.c in_next, in_midi_take, in_idle), tried to break, in fm1-emu with
the test module tests/modules/drawmidi, which draws the whole screen without end:
  - notes, clock, start and stop, CCs, from the jack, USB and BLE's way at once: all there, in the order they came,
    also when they pile up while a draw() is long without a wait for the screen;
  - a program change: never within a draw(), nothing sent after it passes it, from any input;
  - drawing from midi(): all is drawn again;
  - a module stopped as too slow in the middle of a draw(): not one call more;
  - the jack sending more than its fifo holds: what it held ends, the pedal up and all notes off after it, and what
    follows is read from a message's start;
  - the same module without HB_F_DRAW_MIDI: nothing at all within a draw(); with HB_F_MIDI_RT too: its start and stop on time;
and two queues in a native build: hb_fm1.h's (order, full, what a loss leaves) and BLE's (firmware/src/ble/hx_in.h).
  ./build.sh --midi-lat --only --modules none && tests/midi_in_test.py [--fwsc build/fm1-dock-midilat.fwsc]
  tests/midi_in_test.py --native               those two only: no emulator, no toolchain (CI)"""
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SRC / "tools"), str(SRC / "tests")]
import dock  # noqa: E402
import midi_late_test as ml  # noqa: E402

FWSC = Path(sys.argv[sys.argv.index("--fwsc") + 1]).resolve() if "--fwsc" in sys.argv else SRC / "build" / "fm1-dock-midilat.fwsc"
failures = []


def check(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'}  {what}", flush=True)
    if not ok:
        failures.append(what)


def run(kept, jack, usb, end, mod="drawmidi"):
    with tempfile.TemporaryDirectory() as d:
        flash, ram = Path(d) / "f", Path(d) / "r"
        flash.write_bytes(kept.read_bytes())
        ml.live(FWSC, ",".join(f"{t}:m{m}" for t, m in jack), end, flash, ram, strict=True, usb=";".join(f"{t}:{m}" for t, m in usb) or None)
        b = ram.read_bytes()
    syms = (SRC / "build" / "modules" / mod / "module.syms").read_text()

    def u32(name, n=1):
        at = int(re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", syms, re.M).group(1), 16) - 0x01C00000
        return struct.unpack_from(f"<{n}I", b, at)
    n = u32("dm_n")[0]
    return {"log": [(v >> 24, v >> 16 & 255, v >> 8 & 255, v & 255) for v in u32("dm_log", n)], "bad": u32("dm_bad", 4),
            "full": u32("dm_full")[0], "text": dock.read_log(b)}


def msg(m):
    x = bytes.fromhex(m)
    return x[0], x[1] if len(x) > 1 else 0, x[2] if len(x) > 2 else 0


def came(jack, usb):                            # what must arrive, in this order (channel 16 of USB: BLE's, channel 1)
    ev = sorted([(t, 0, msg(m)) for t, m in jack] + [(t, 1, msg(m)) for t, m in usb], key=lambda x: x[0])
    return [((s & 0xF0) if src and s & 15 == 15 and s < 0xF0 else s, a, b) for _, src, (s, a, b) in ev]


def main():
    if "--native" in sys.argv:
        native()
        sys.exit(bool(failures))
    r = subprocess.run([sys.executable, str(SRC / "tools" / "hbmod.py"), str(SRC / "tests" / "modules" / "drawmidi")], cwd=SRC,
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)
    kept = ml.deployed(FWSC, (SRC / "build" / "modules" / "drawmidi.dock").read_bytes())
    other = {}
    for name, flags in (("drawmidi_plain", "0"), ("drawmidi_rt", "(HB_F_DRAW_MIDI | HB_F_MIDI_RT)")):
        m = SRC / "build" / "midi_late" / name  # (in the tree: the toolchain may run in a container that sees only that)
        shutil.copytree(SRC / "tests" / "modules" / "drawmidi", m, dirs_exist_ok=True)
        c = m / "drawmidi.c"
        c.write_text(f"#define DM_FLAGS {flags}\n" + c.read_text())
        r = subprocess.run([sys.executable, str(SRC / "tools" / "hbmod.py"), str(m)], cwd=SRC, capture_output=True, text=True)
        if r.returncode:
            raise SystemExit(r.stdout + r.stderr)
        other[name] = ml.deployed(FWSC, (SRC / "build" / "modules" / f"{name}.dock").read_bytes())
    T = 4000
    # (a step of 5 ms between any two: more than a message takes on the jack, so the order they came in is known)
    order_j, order_u = [], []
    for i in range(120):
        t = T + i * 30
        order_j += [(t, f"90{40 + i % 40:02x}64"), (t + 5, "f8"), (t + 20, ("fa", "fc", "fb")[i % 3])]
        order_u += [(t + 10, f"9f{41 + i % 40:02x}50"), (t + 15, f"b04a{i:02x}"), (t + 25, f"80{40 + i % 40:02x}00")]
    pc_j = [(T + i * 40, f"90{40 + i % 40:02x}64") for i in range(80)]
    pc_u = [(T + 10 + i * 40, f"c0{i:02x}" if i % 4 == 0 else f"b0{(0, 32, 74)[i % 3]:02x}05") for i in range(80)]
    pile_j = sorted(order_j + [(T + i * 600 + 2, "b01628") for i in range(6)])   # (400 ms without a wait, again and again)
    draw_j = [(T, "b01501"), (T + 500, "b01501")]
    slow_j = [(T, "b01401")] + [(T + 20 + 10 * i, f"90{40 + i % 40:02x}64") for i in range(200)]
    lost_j = [(T, "b0163c"), (T + 1, "b04000"), (T + 2, "922840")] + [(T + 60 + i, f"{'90' if i % 2 else '80'}{40 + i % 40:02x}40") for i in range(500)]
    lost_j += [(T + 2500 + 40 * i, f"94{10 + i:02x}22") for i in range(20)]   # (after it: whole again)
    # the same from a sender that gives its status once and never again (running status): three notes of two bytes at a time
    once_j = [(T, "b0163c"), (T + 2, "902840")] + [(T + 60 + 2 * i, "".join(f"{40 + (i + k) % 40:02x}{(i + k) % 2 * 64:02x}" for k in range(3))) for i in range(260)]
    once_j += [(T + 2500 + 40 * i, f"{10 + i:02x}22") for i in range(20)]
    with ThreadPoolExecutor(8) as ex:
        a, q, p, d, s, o, plain, rtm, once = ex.map(lambda x: run(other[x[3]] if len(x) > 3 else kept, *x), [(order_j, order_u, T + 4200), (pile_j, order_u, T + 4400), (pc_j, pc_u, T + 3800),
                                                         (draw_j, [], T + 1500), (slow_j, [], T + 3000), (lost_j, [], T + 4000),
                                                         (order_j, order_u, T + 4200, "drawmidi_plain"), (order_j, order_u, T + 4200, "drawmidi_rt"),
                                                         (once_j, [], T + 4000)])
    for name, x, j, u in (("order", a, order_j, order_u), ("piled up", q, pile_j, order_u), ("program changes", p, pc_j, pc_u)):
        want, got = came(j, u), [m[1:] for m in x["log"]]
        at = next((i for i, (g, w) in enumerate(zip(got, want)) if g != w), min(len(got), len(want)))
        check(got == want, f"{name}: {len(got)} of {len(want)} messages, in the order they came"
              + ("" if got == want else f"; from #{at}: {got[at:at + 4]} for {want[at:at + 4]}"))
        inside = sum(m[0] != 0 for m in x["log"])
        check(inside > len(want) / 4, f"{name}: {inside} of them within a draw()")
        check(not any(x["bad"]), f"{name}: nothing the module must never see {x['bad']}")
    check(d["full"] >= 3, f"drawing from midi(): all drawn again ({d['full']} full draws)")
    check(s["bad"][2] == 0 and s["bad"][1] == 0, f"stopped as too slow while it draws: no call after it {s['bad']}")
    check("too slow" in s["text"] or "stopped" in s["text"] or "overload" in s["text"], "... and it was stopped")
    got = [m[1:] for m in o["log"]]
    all_off = [m for c in range(16) for m in ((0xB0 | c, 64, 0), (0xB0 | c, 123, 0))]
    at = next((i for i in range(len(got)) if got[i] == (0xB0, 123, 0)), 0)
    ends = [m for m in got[at - 1:] if m in all_off]
    check(at and ends == all_off, f"the jack's fifo over-full ({len(got)} messages of {len(lost_j)}): the pedal up and all notes off")
    held = set()
    for st, n, v in got:
        if st & 0xE0 == 0x80:
            held = held | {(st & 15, n)} if st & 16 and v else held - {(st & 15, n)}
        if st < 0xF0 and st & 0xF0 == 0x90 and st & 15 == 4:
            held.discard((4, n))
    check(not held, f"... and each note it held has its own note-off {sorted(held)[:4]}")
    check([m for m in got if m[0] == 0x94] == [(0x94, 10 + i, 0x22) for i in range(20)] and
          all(m in set(msg(x) for _, x in lost_j) | set(all_off) | {(0x80 | m[0] & 15, m[1], 0)} for m in got), "... and no message is made of two halves")
    got = [m[1:] for m in once["log"]]
    check([m for m in got if m[2] == 0x22] == [(0x90, 10 + i, 0x22) for i in range(20)] and got.count((0xB0, 123, 0)) == 1,
          f"... and from a sender that never repeats its status: all notes off once ({got.count((0xB0, 123, 0))}), then whole again")
    want = came(order_j, order_u)
    check([m[1:] for m in plain["log"]] == want, "without HB_F_DRAW_MIDI: all there, in order")
    check(not any(m[0] for m in plain["log"]), "... and none within a draw()")
    rt, notes = ([m[1:] for m in rtm["log"] if (m[1] >= 0xF8) == k] for k in (True, False))
    check(rt == [m for m in want if m[0] >= 0xF8] and notes == [m for m in want if m[0] < 0xF8], "with HB_F_MIDI_RT: clock and transport all there, notes too, each in order")
    native()
    print("all passed" if not failures else f"{len(failures)} FAILED")
    sys.exit(bool(failures))


NATIVE = r'''
#include <stdio.h>
#include <string.h>
#include "hb_fm1.h"
#define CK(c) do { if (!(c)) { printf("line %d: %s\\n", __LINE__, #c); return 1; } } while (0)
static uint32_t now;
static uint32_t tk(void) { return now; }
static int get(uint32_t *m) { uint8_t s, a, b; if (!midi_get(&s, &a, &b)) return 0; *m = s << 16 | a << 8 | b; return 1; }
int main(void) {
    uint32_t m, i, seed = 1, w = 0, r = 0;
    static uint32_t q[1 << 20];
    static hb_host_t h;
    h.ticks = tk; H = &h;
    CK(hbf_now());
    hbf_midi(0x90, 60, 100); hbf_midi(0xfc, 0, 0); hbf_midi(0x80, 60, 0); hbf_midi(0xfa, 0, 0);
    CK(!hbf_now()); now += 256 * 100;
    CK(get(&m) && m == 0x903c64); CK(get(&m) && m == 0xfc0000); CK(get(&m) && m == 0x803c00); CK(get(&m) && m == 0xfa0000);
    CK(!get(&m) && hbf_now());
    CK(hbf_tr.on == 1 && hbf_tr.on_max == 100 && hbf_tr.off == 1 && hbf_tr.off_max == 100 && hbf_tr.rt == 2);
    hbf_midi(0xb0, 73, 1); CK(!hbf_now()); CK(get(&m)); CK(hbf_now());
    for (i = 0; i < 200000; i++) {              /* any mix, never full: exactly what was put in, in order */
        seed = seed * 1103515245u + 12345u;
        if ((seed >> 16) % 5 < 3 && w - r < 40) {
            uint32_t x = (seed >> 8) % 3 ? 0x903c00 | (1 + i % 127) : 0xf80000;
            hbf_midi(x >> 16, x >> 8 & 255, x & 255); q[w++ % (1 << 20)] = x;
        } else if (get(&m)) { CK(r < w && m == q[r % (1 << 20)]); r++; } else CK(r == w);
    }
    while (get(&m)) { CK(m == q[r % (1 << 20)]); r++; }
    CK(r == w);
    for (i = 0; i < 500; i++) hbf_midi(0xb0, 74, i & 127);   /* CCs without end leave room for the notes' ends */
    for (i = 0; i < 20; i++) hbf_midi(0x80, 40 + i, 0);
    for (i = r = w = 0; get(&m); i++) { r += m >> 16 == 0x80; if (m >> 8 == 0xb04a) w = m & 255; }
    CK(r == 20 && i < 128 && w == (499 & 127));             /* ... and the last value is the one that stays */
    for (i = 0; i < HBF_MQ / 2; i++) hbf_midi(0xb0, 74, i & 127);   /* CCs, then a bank, a program, a note: all in order */
    hbf_midi(0xb0, 0, 1); hbf_midi(0xc0, 3, 0); hbf_midi(0x90, 60, 100);
    for (i = 0; i < HBF_MQ / 2; i++) CK(get(&m) && m >> 8 == 0xb04a);
    CK(get(&m) && m == 0xb00001); CK(get(&m) && m == 0xc00300); CK(get(&m) && m == 0x903c64); CK(!get(&m) && hbf_now());
    for (i = 0; i < 200; i++) hbf_midi(0xf8, 0, 0);          /* ticks without end leave room for start and stop */
    hbf_midi(0xfc, 0, 0); hbf_midi(0xfa, 0, 0);
    for (i = 0; get(&m) && m == 0xf80000; i++) ;
    CK(i > 0 && m == 0xfc0000); CK(get(&m) && m == 0xfa0000); CK(!get(&m) && hbf_now());
    for (i = 0; i < HBF_MQ / 2; i++) hbf_midi(0xb0, 6, i & 127);   /* a data entry never takes another's place */
    hbf_midi(0xb0, 101, 0); hbf_midi(0xb0, 6, 99);
    for (i = 0; get(&m); i++) CK(m == (0xb00600 | (i & 127)));
    CK(i == HBF_MQ / 2);
    for (i = 0; i < 300; i++) hbf_midi(0x82, i & 127, 0);    /* even they did not fit: the notes end on that channel, */
    hbf_midi(0xb2, 32, 7); hbf_midi(0xc2, 5, 0); hbf_midi(0x92, 60, 100); hbf_midi(0x85, 1, 0);   /* the program is made up for, */
    for (i = 0; i < HBF_MQ; i++) CK(get(&m) && m >> 16 == 0x82);                                  /* no note is played before that */
    CK(!hbf_now());
    CK(get(&m) && m == 0xb24000); CK(get(&m) && m == 0xb27b00); CK(get(&m) && m == 0xb22007); CK(get(&m) && m == 0xc20500);
    CK(get(&m) && m == 0xb54000); CK(get(&m) && m == 0xb57b00); CK(!get(&m) && hbf_now());
    hbf_midi(0x92, 60, 100); CK(get(&m) && m == 0x923c64);
    return 0;
}
'''
BLE = r'''
#include <stdint.h>
#include <stdio.h>
#define CK(c) do { if (!(c)) { printf("line %d: %s\\n", __LINE__, #c); return 1; } } while (0)
#define BLE_API static
#define BMQ 64u
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
static uint32_t got[1000], n, room;
static int take(uint32_t p) { if (!room) return 0; room--; got[n++] = p >> 8; return 1; }
static struct { int (*midi_in)(uint32_t); } H = {take}, *host = &H;
static uint8_t on = 1; static volatile uint8_t release;
#include "hx_in.h"
static void in(uint32_t st, uint32_t a, uint32_t b) { ble_app_midi_in((st >= 0xF8 ? 15 : st >> 4) | st << 8 | a << 16 | b << 24, 0, 0); }
int main(void) {
    uint32_t i, r;
    room = 1000;
    in(0x90, 60, 100); in(0xb0, 64, 127); hx_in_poll();
    CK(n == 2);
    room = 0;                                   /* the host's ring is full for a while */
    for (i = 0; i < 100; i++) { in(0xb0, 74, i); in(0xf8, 0, 0); in(0x90, 61, 1); }
    in(0x80, 60, 0); in(0xc0, 3, 0); in(0xfc, 0, 0); in(0xb0, 64, 0);
    hx_in_poll(); CK(n == 2);
    room = 1000; hx_in_poll();
    CK(n > 6 && got[n - 4] == 0x003c80 && got[n - 3] == 0x0003c0 && got[n - 2] == 0xfc && got[n - 1] == 0x0040b0 && !release);
    in(0x80, 61, 0); in(0x95, 70, 9); in(0xb5, 64, 127); hx_in_poll(); r = n; room = 0;
    for (i = 0; i < 70; i++) in(0x81, i, 0);    /* even a note's end did not fit: what is held ends, the pedal too */
    room = 65; hx_in_poll(); CK(release);       /* (the host full again half way) */
    room = 1000; hx_in_poll();
    CK(n == r + 64 + 2 && got[n - 2] == 0x4685 && got[n - 1] == 0x40b5 && !release && !held_ped);
    return 0;
}
'''


def native():
    for src, inc, what in ((NATIVE, (SRC / "firmware" / "dock", SRC / "modules" / "lib"), "hb_fm1.h: the order with clock, a full queue, what a loss leaves"),
                           (BLE, (SRC / "firmware" / "src" / "ble",), "hx_in.h (BLE): a full queue, what a loss leaves")):
        with tempfile.TemporaryDirectory() as d:
            c = Path(d) / "t.c"
            c.write_text(src)
            r = subprocess.run(["cc", "-std=gnu11", "-O2", "-w", *(f"-I{i}" for i in inc), str(c), "-o", f"{d}/t"], capture_output=True, text=True)
            r = r if r.returncode else subprocess.run([f"{d}/t"], capture_output=True, text=True)
        check(r.returncode == 0, what + ("" if not r.returncode else ": " + (r.stdout + r.stderr)[-600:]))


if __name__ == "__main__":
    main()
