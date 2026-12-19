#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VAZ: .vap patches small, for a module's flash banks and the wire: each patch is its name and the fields that differ
from a default patch (DEFAULT below: neutral values, not any tone's), as (field gap, value - default) pairs in
varints (zigzag for the value). A patch that would not be smaller goes raw.

  record   kind u8 (0 sparse, 1 raw), name[16], then sparse: varint n, n x (varint gap, varint zigzag(delta));
           raw: the VAP2 fields (int16 LE, VC_N + 4 x VP_N); then trailers, each a tag and its bytes:
           'M' n, n x int8: the MFX fields (VARIA's effect; a record without one: off); 'A' and 8 bytes: VARIA's
           arpeggiator (the module writes it on SAVE, before any 'M': a VARIA before the MFX reads it there).
           A VARIA before the MFX plays a record with an 'M' trailer without its effect.
  pack     "VAZP", then records, each [varint length][record]   (what send.py sends for a set)

    tools/vapz.py pack OUT.vaz FILE.vap ...      a pack of .vap files (VAP1, VAP2 or VAP3)
    tools/vapz.py stat FILE.vap ...              their sizes, compressed
    tools/vapz.py header                         -> engine/vaz_default.h (the default, for a decoder in C)"""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import vapatch as V  # noqa: E402

NC, NP, NX = len(V.COMMON), len(V.PARTIAL), len(V.MFX)
NF_VAZ = NC + 4 * NP                    # the fields a record's body holds (VAP2's); the MFX ones go in its 'M' trailer
NF = NF_VAZ + NX                        # a VAP3's

# neutral values: a VA saw partial switched off, open filter, full levels, the converter's own defaults
COMMON_D = dict(LEVEL=127, BEND_UP=2, BEND_DW=2, UNISON_SIZE=4, UNISON_DETN=20, RING12=127, RING34=127,
                XMOD12_DEPTH=1200, XMOD34_DEPTH=1200, XMOD_OSC1=127, XMOD_OSC3=127, PHASE_LOCK=1)
PART_D = dict(PW=64, SSAW_DETUNE=64, FAT=64, OSC_ATT=255, WAV_GAIN=3, RX_BEND=1, LEVEL=127, RX_EXPR=1, RX_HOLD=1,
              FMODE=1, SVF_TYPE=1, CUTOFF=1023, CUTOFF_KF_BP=60, POLES=4, ADSR=1, AENV_T4=300, AENV_L1=1023,
              AENV_L2=1023, AENV_L3=1023, EQ_LO_FREQ=200, EQ_MID_FREQ=1000, EQ_MID_Q=10, EQ_HI_FREQ=2000,
              DLY_NOTE=12, RANGE=1, KRANGE_UP=127, VRANGE_LO=1, VRANGE_UP=127, LFO1_FORM=1, LFO1_RATE=650,
              LFO1_NOTE=12, LFO1_STEP_MAX=15, LFO1_NSTEPS=16, LFO2_FORM=1, LFO2_RATE=650, LFO2_NOTE=12,
              LFO2_STEP_MAX=15, LFO2_NSTEPS=16)
DEFAULT = [COMMON_D.get(k, 0) for k in V.COMMON] + [PART_D.get(k, 0) for k in V.PARTIAL] * 4 + [0] * NX   # (MFX off)


def fields(vap):
    """a .vap's name and its VAP3 fields (a VAP2 gets MFX off, a VAP1 also the four it lacks as 0)"""
    vals = V.values(vap)
    assert len(vals) == NF
    return vap[4:20], vals


def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def zz(v):
    return (v << 1) ^ (v >> 31) if v >= 0 else ((-v) << 1) - 1


def record(vap):
    name, vals = fields(vap)
    base, x = vals[:NF_VAZ], vals[NF_VAZ:]
    pairs = [(i, v - DEFAULT[i]) for i, v in enumerate(base) if v != DEFAULT[i]]
    body, last = bytearray(varint(len(pairs))), -1
    for i, d in pairs:
        body += varint(i - last) + varint(zz(d))
        last = i
    raw = struct.pack(f"<{NF_VAZ}h", *base)
    rec = bytes([0]) + name + body if len(body) < len(raw) else bytes([1]) + name + raw
    if x[0]:                                    # the MFX: an 'M' trailer (none: off)
        rec += b"M" + bytes([NX]) + struct.pack(f"<{NX}b", *x)
    return rec


def decode(rec):
    """record -> VAP3 bytes (what the module's decoder must give, bit for bit)"""
    name = rec[1:17]
    vals, p = list(DEFAULT), 17
    if rec[0] == 1:
        vals[:NF_VAZ] = struct.unpack(f"<{NF_VAZ}h", rec[17:17 + 2 * NF_VAZ])
        return V.MAGIC + name + struct.pack(f"<{NF}h", *vals[:NF_VAZ], *trailers(rec, 17 + 2 * NF_VAZ))

    def rd():
        nonlocal p
        n, s = 0, 0
        while True:
            b = rec[p]
            p += 1
            n |= (b & 0x7F) << s
            s += 7
            if not b & 0x80:
                return n
    n, at = rd(), -1
    for _ in range(n):
        at += rd()
        z = rd()
        vals[at] = DEFAULT[at] + ((z >> 1) ^ -(z & 1))
    return V.MAGIC + name + struct.pack(f"<{NF}h", *vals[:NF_VAZ], *trailers(rec, p))


def trailers(rec, p):
    """the MFX fields from a record's trailers (from p): its 'M' one's, else off; an 'A' (the arp's) is passed over"""
    x = [0] * NX
    while p < len(rec):
        if rec[p] == ord("A") and p + 9 <= len(rec):
            p += 9
        elif rec[p] == ord("M") and p + 2 <= len(rec) and p + 2 + rec[p + 1] <= len(rec):
            n = min(rec[p + 1], NX)
            x[:n] = struct.unpack(f"<{n}b", rec[p + 2:p + 2 + n])
            p += 2 + rec[p + 1]
        else:
            break
    return x


def pack(vaps):
    out = bytearray(b"VAZP")
    for v in vaps:
        r = record(v)
        out += varint(len(r)) + r
    return bytes(out)


def header():
    rows = ", ".join(str(v) for v in DEFAULT[:NF_VAZ])
    (ROOT / "engine/vaz_default.h").write_text(
        "/* SPDX-License-Identifier: GPL-3.0-only */\n/* Generated by tools/vapz.py header: VAZ's default patch "
        "(neutral values), the fields of a VAP2 after its name (a record's body; the MFX fields: its 'M' trailer) */\n"
        f"#define VAZ_NF {NF_VAZ}\nstatic const int16_t VAZ_DEFAULT[VAZ_NF] = {{{rows}}};\n")


def main(a):
    if a[:1] == ["header"]:
        header()
        print(f"engine/vaz_default.h: {NF_VAZ} fields")
    elif a[:1] == ["stat"]:
        sizes = []
        for f in a[1:]:
            v = Path(f).read_bytes()
            r = record(v)
            assert fields(decode(r))[1] == fields(v)[1], f
            sizes.append(len(r))
        s = sorted(sizes)
        print(f"{len(s)} patches: {sum(s)} B ({sum(s) / 1024:.1f} KiB), mean {sum(s) / len(s):.0f}, median {s[len(s) // 2]},"
              f" max {s[-1]} B; raw {len(s) * V.SIZE} B")
    elif a[:1] == ["pack"]:
        data = pack([Path(f).read_bytes() for f in a[2:]])
        Path(a[1]).write_bytes(data)
        print(f"{a[1]}: {len(a) - 2} patches, {len(data)} B")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
