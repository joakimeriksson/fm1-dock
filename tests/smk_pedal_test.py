#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The SMK-37's pedal jack (firmware/src/dock.c smk_pedal, OPTIONS > PEDAL) on this computer: smk_expr and smk_pedal
are taken out of dock.c as they are and run against simulated jack readings, once a scan frame.
  tests/smk_pedal_test.py [DOCK.C]            (cc on the PATH; DOCK.C: another dock.c, as one from before)
  - SUSTAIN: a normally-open and a normally-closed switch, five presses each with contact bounce: one CC 64 127 and
    one CC 64 0 a press; PEDAL changed while it is down lets go;
  - EXPRESSION: a pedal there at power-on, swept heel to toe: CC 11 from 0 to 127, nothing for jitter at rest;
  - EXPRESSION, the pedal plugged in after power-on (the jack read the empty ~985 until then, and the plug's way in
    passes it): toe down still reaches 127 (it stopped at about 57 %), heel down 0;
  - the pedal pulled out and another one with a smaller range plugged in: that one reaches 0 and 127 too;
  - a pedal resting at an end at power-on, and one whose toe end reads near the empty jack's: 0 to 127 too;
  - nothing plugged in: nothing sent."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#define HB_F_EXPR 64u
typedef struct { uint32_t flags; } hb_module_t;
enum { IN_KEY, IN_OUTER, IN_PAD, IN_CTRL };
#define IN_NOKEY 0xFFu
typedef struct { uint8_t src, st, d1, d2, key, ch, sch; } in_ev_t;
PEDAL_ENUM
struct { uint32_t frames; uint16_t pedal; } fm1_in;
static uint32_t smk_ch, MODE;
static uint32_t opt_pedal(void) { return MODE; }
static int on64, off64, n11, lo11 = 999, hi11 = -1, last11 = -1;
static void cc(uint32_t d1, uint32_t d2)
{
    if (d1 == 64) { if (d2) on64++; else off64++; }
    if (d1 == 11) { n11++; last11 = (int)d2; if ((int)d2 < lo11) lo11 = (int)d2; if ((int)d2 > hi11) hi11 = (int)d2; }
}
static void smk_send_ch(const hb_module_t *m, uint32_t s, uint32_t d1, uint32_t d2, uint32_t ch) { (void)m; (void)s; (void)ch; cc(d1, d2); }
static void in_midi_out(const in_ev_t *e) { cc(e->d1, e->d2); }
FUNCTIONS
static hb_module_t B3 = {HB_F_EXPR};
static void frame(int v) { fm1_in.frames++; fm1_in.pedal = (uint16_t)(v < 0 ? 0 : v > 1023 ? 1023 : v); smk_pedal(&B3); }
static void hold(int v, int n, int jit) { for (int i = 0; i < n; i++) frame(v + (jit ? rand() % (2 * jit + 1) - jit : 0)); }
static void sweep(int a, int b, int n) { for (int i = 0; i <= n; i++) frame(a + (b - a) * i / n); }
static void plug(int from, int to) { for (int i = 0; i < 6; i++) { hold(to, 2, 0); hold(from, 1, 0); } hold(to, 40, 2); }
int main(int argc, char **argv)
{
    int c = atoi(argv[1]), k;
    srand(1);
    MODE = c < 10 ? PEDAL_SUSTAIN : PEDAL_EXPR;
    int rest = c == 16 ? 40 : c == 1 || (c >= 10 && c != 10) ? 985 : c == 2 ? 60 : 300;
    hold(rest, 320, 2);                         /* power-on: what the jack reads */
    switch (c) {
    case 1: case 2:                             /* a switch pedal: open 985 / closed 60 at rest */
        for (k = 0; k < 5; k++) { int dn = c == 1 ? 60 : 985; hold(dn, 1, 0); hold(rest, 1, 0); hold(dn, 200, 3); hold(rest, 300, 3); }
        hold(c == 1 ? 60 : 985, 100, 2); MODE = PEDAL_OFF; hold(c == 1 ? 60 : 985, 20, 2);
        break;
    case 10:                                    /* in at power-on (heel down, 300), swept 40 .. 560 */
        for (k = 0; k < 3; k++) { sweep(300, 40, 200); hold(40, 60, 2); sweep(40, 560, 300); hold(560, 60, 2); sweep(560, 300, 150); }
        { hold(300, 60, 3); int n = n11; hold(300, 1200, 3); printf("jitter %d ", n11 - n); }
        break;
    case 11:                                    /* plugged in after power-on, heel down (40), then swept */
        hold(985, 500, 2); plug(985, 40);
        for (k = 0; k < 3; k++) { sweep(40, 560, 300); hold(560, 60, 2); sweep(560, 40, 300); hold(40, 60, 2); }
        sweep(40, 560, 300); hold(560, 60, 2);
        break;
    case 12:                                    /* plugged in after power-on toe down (560), then swept */
        plug(985, 560);
        for (k = 0; k < 3; k++) { sweep(560, 40, 300); hold(40, 60, 2); sweep(40, 560, 300); hold(560, 60, 2); }
        break;
    case 13:                                    /* that one out (985 for 2 s), another one in: 300 .. 700 */
        plug(985, 40);
        for (k = 0; k < 2; k++) { sweep(40, 560, 300); hold(560, 60, 2); sweep(560, 40, 300); hold(40, 60, 2); }
        plug(40, 985); hold(985, 1300, 2); plug(985, 300);
        lo11 = 999; hi11 = -1;
        for (k = 0; k < 3; k++) { sweep(300, 700, 300); hold(700, 60, 2); sweep(700, 300, 300); hold(300, 60, 2); }
        sweep(300, 700, 300); hold(700, 60, 2);
        break;
    case 16:                                    /* in at power-on, resting heel down (40): swept to 560 and back */
        for (k = 0; k < 3; k++) { sweep(40, 560, 300); hold(560, 60, 2); sweep(560, 40, 300); hold(40, 60, 2); }
        break;
    case 15:                                    /* plugged in later, its toe end ~960 (near the empty jack's 985) */
        plug(985, 40);
        for (k = 0; k < 3; k++) { sweep(40, 960, 300); hold(960, 60, 2); sweep(960, 40, 300); hold(40, 60, 2); }
        sweep(40, 960, 300); hold(960, 60, 2);
        break;
    case 14:                                    /* nothing plugged in */
        hold(985, 5000, 3);
        break;
    }
    printf("on64 %d off64 %d cc11 %d range %d..%d last %d\n", on64, off64, n11, lo11, hi11, last11);
    return 0;
}
"""
failures = []


def check(case, ok, why):
    print(f"  {'ok  ' if ok else 'FAIL'} {case}: {why}")
    if not ok:
        failures.append(case)


def take(text, name):
    """a function of dock.c, from its line to the closing brace at the start of a line"""
    m = re.search(rf"^static [^\n]*\b{name}\(.*?^}}\n", text, re.M | re.S)
    if not m:
        raise SystemExit(f"{name} not found in dock.c")
    return m.group(0)


def main():
    dock = Path(sys.argv[1] if len(sys.argv) > 1 else SRC / "firmware" / "src" / "dock.c").read_text()
    enum = re.search(r"^enum \{ PEDAL_SUSTAIN[^\n]*\n", dock, re.M).group(0)
    c = HARNESS.replace("PEDAL_ENUM", enum).replace("FUNCTIONS", take(dock, "smk_expr") + take(dock, "smk_pedal"))
    with tempfile.TemporaryDirectory() as wd:
        (Path(wd) / "p.c").write_text(c)
        exe = Path(wd) / "p"
        subprocess.run(["cc", "-std=c99", "-Wall", "-Wno-unused-function", "-o", str(exe), str(Path(wd) / "p.c")], check=True)

        def run(n):
            out = subprocess.run([str(exe), str(n)], capture_output=True, text=True, check=True).stdout
            v = dict(re.findall(r"(\w+) (-?\d+)", out))
            r = re.search(r"range (-?\d+)\.\.(-?\d+)", out)
            return {k: int(x) for k, x in v.items()} | {"lo": int(r.group(1)), "hi": int(r.group(2))}, out.strip()
        for n, what in ((1, "normally open"), (2, "normally closed")):
            v, out = run(n)
            check(f"sustain {what}", v["on64"] == 6 and v["off64"] == 6 and v["cc11"] == 0,
                  f"5 presses with bounce, then PEDAL OFF while down: {out}")
        v, out = run(10)
        check("expression at power-on", v["lo"] == 0 and v["hi"] == 127 and v["jitter"] == 0, out)
        for n, what in ((11, "heel down"), (12, "toe down")):
            v, out = run(n)
            check(f"expression plugged in later, {what}", v["lo"] == 0 and v["hi"] == 127 and v["last"] in (0, 127), out)
        v, out = run(13)
        check("another pedal", v["lo"] == 0 and v["hi"] == 127, f"the first out, a smaller one in: {out}")
        v, out = run(16)
        check("expression at power-on, heel down", v["lo"] == 0 and v["hi"] == 127, f"resting at an end: {out}")
        v, out = run(15)
        check("expression plugged in later, toe end near the empty jack", v["lo"] == 0 and v["hi"] >= 125, out)
        v, out = run(14)
        check("nothing plugged in", v["cc11"] == 0 and v["on64"] == 0, out)
    if failures:
        raise SystemExit(f"FAILED: {', '.join(failures)}")
    print("all ok")


if __name__ == "__main__":
    sys.exit(main())
