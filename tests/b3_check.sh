#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# B3 ORGAN (modules/b3) on this computer: its real code on a fake fm1-dock host (tests/b3_host.c), with gcc, once as an
# FM-1's host and once as an SMK-37's. No chip, no toolchain, no keyboard: it checks the port's logic (keys and their
# LEDs, buttons, knobs, pads and their lights, faders, MIDI in and out, PLAY's notes, saving, the second core), not the
# JieLi build and not the sound on the unit.
#   tests/b3_check.sh
set -u
SRC="$(cd "$(dirname "$0")/.." && pwd)"
MOD="$SRC/modules/b3"
OUT="$SRC/build/host"
mkdir -p "$OUT"
bad=0
run() {                                  # one scenario, without the module's log lines; count a failure
    out="$("$@")"
    rc=$?
    printf '%s\n' "$out" | grep -v '^  LOG'
    [ "$rc" -eq 0 ] || bad=$((bad + 1))
}

for B in 0 1; do
    if [ "$B" -eq 1 ]; then NAME="SMK-37"; SCEN="basic chord pads padlights padrgb buttons faders outer nonote userpgm board"; else NAME="FM-1"; SCEN="basic chord keyleds buttons outer midi nonote userpgm board"; fi
    echo "=============== the host is an $NAME ==============="
    gcc -O1 -fno-builtin -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable -I"$MOD" -I"$SRC/firmware/dock" -I"$SRC/modules/lib" -DBOARD_SMK37=$B \
        "$SRC/tests/b3_host.c" -o "$OUT/b3_host_$B" || exit 2
    for s in $SCEN; do run "$OUT/b3_host_$B" "$s"; done
    rm -f "$OUT/b3_set_$B.bin"
    run "$OUT/b3_host_$B" save "$OUT/b3_set_$B.bin"   # settings saved after 2 s of quiet ...
    run "$OUT/b3_host_$B" load "$OUT/b3_set_$B.bin"   # ... and found again at the next start
    echo "[cores] the same playing on one core and on two must give the same sound"
    a="$(C1=0 "$OUT/b3_host_$B" cores | grep '^HASH' | cut -d' ' -f2)"
    b="$(C1=1 "$OUT/b3_host_$B" cores | grep '^HASH' | cut -d' ' -f2)"
    if [ -n "$a" ] && [ "$a" = "$b" ]; then echo "  ok   checksums equal ($a)"; else echo "  FAIL checksums differ ($a / $b)"; bad=$((bad + 1)); fi
done

if [ "$bad" -eq 0 ]; then echo "ALL PASSED"; else echo "$bad scenario(s) FAILED"; fi
exit "$bad"
