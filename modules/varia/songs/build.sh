#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# VARIA's songs (.hbk) from their MIDI files, as committed: the parts' first patches (the public set's: 9 + n - 1 is
# its patch n; 57..64 the ones with an MFX), their levels and the kit (the drum track's program). Phase Shift's MIDI
# file is made by make_phase_shift.py, Wide Open's by make_wide_open.py (its mix, --set:
# sends, WIDTH, duck, delay and reverb). render.py makes their audio.   modules/varia/songs/build.sh
set -e
cd "$(dirname "$0")"
M="python3 ../../../tools/midi2hbk.py"
$M lift-off.mid -o lift-off.hbk --module VARIA --layout varia --pc 26,9,68,37,1 --level 127,120,127,127
$M zero-g-circuit.mid -o zero-g-circuit.hbk --module VARIA --layout varia --pc 65,43,45,50,3 --level 114,95,114,90,-1
$M orbital-tides.mid -o orbital-tides.hbk --module VARIA --layout varia --pc 66,64,67,59,4 --level 120,106,127,115,-1
$M phase-shift.mid -o phase-shift.hbk --module VARIA --layout varia --pc 65,66,72,67,5 --level 110,112,112,96,-1
$M wide-open.mid -o wide-open.hbk --module VARIA --layout varia --pc 19,30,28,52,6 --level -1,-1,-1,-1,104 --cc 74,7 \
  --set 1:91=46,1:93=100,1:95=98,2:91=44,2:94=44,2:95=50,2:93=100,3:94=50,3:91=40,3:95=74,3:93=110,4:95=104,4:91=0,4:93=0,5:91=14,5:14=0,5:22=34,1:85=70,1:86=52,1:87=84
# VARIA's page serves copies of the songs and the set (docs/varia/files/): kept in step with them here
cp lift-off.hbk lift-off.mid zero-g-circuit.hbk zero-g-circuit.mid orbital-tides.hbk orbital-tides.mid phase-shift.hbk \
   phase-shift.mid wide-open.hbk wide-open.mid ../../../docs/varia/files/
cp ../sets/varia-public-64.vaz ../../../docs/varia/files/
