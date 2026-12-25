#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""fm1-dock on the M-Vave SMK-37 in fm1-emu (fm1-live, headless; its SMK-37 board from the package's identity):
  ./build.sh --board smk37 && tests/smk_test.py        (FM1_LIVE: an fm1-live that takes SMK-37 velocities, the
                                                       analog inputs `ms:aN:V` and FM1_USB_SEND=@file)
  - boot: the unit's key curves read, the three modules of the package checked, no BLUETOOTH; a key plays the sine;
  - the radio's trims: stock's VM (as stock v016 writes it) anywhere in its region is found and copied into the
    settings at boot, at its start (0x9D000) and in its last sector (0xBF000);
  - keys: the middle 27 play as the FM-1's, the outer ones (C3, C6) as notes beyond them, with their velocity;
    CS-1 (picked with PATCH, K2 and SCALE) plays a hard key louder than a soft one;
  - the outer keys into test modules (tests/modules/keytap, built with tools/hbmod.py): a synth with no panel gets
    them in note() as the middle keys, on channel 1 also with MIDI CH 2; one with its own OCTAVE that asks for its
    keys' notes but does not tell its octave gets them in that octave;
  - extras over USB-MIDI: the pads (notes 36..51, channel 10), a fader (CC 70), the mod wheel (CC 1), the pitch
    wheel (the bend, and back to the centre);
  - deploys over USB (the SMK-37 has no MIDI in jack): FM-1 SID into the first area (from 0x70000), AMB-1 into the
    second (from 0xC2000, above the calibration); the stock firmware's mapping marker goes first; both run; the
    protected ranges (the head, BTIF and the calibration, the stock resources, key_mac) are as they were;
  - BLE-MIDI: none in a new flash; the BLUETOOTH add-on deployed over USB, OFF; FM-1 SID wrote over stock's VM;
    BLUETOOTH ON from the list starts the radio from the copy (as far as
    fm1-emu goes: its start-up program against the emulator's BT registers, then advertising), and from boot after;
  - OCTAVE- held at power-on: the USB rescue, which answers the installers as an SMK-37 (SMK-37 Pro_000)."""
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import dock  # noqa: E402
import hbdeploy  # noqa: E402
import hbmod  # noqa: E402

FWSC = SRC / "build" / "fm1-dock-smk37.fwsc"
BLE_DOCK = SRC / "build" / "modules" / "ble.dock"
DT = (0xB8000, 0xB9000)
AREA1, AREA2 = (0x70000, 0xB8000), (0xC2000, 0xE2000)
PROTECTED = [(0x0, 0x4000), (0xC0000, 0xC2000), (0xF4000, 0xFE000), (0xFF000, 0x100000)]
STOCKTAG = 0xEA000
HS_QUERY = "f0003245000000407ff7"
# stock SMK-37 Pro v016's VM after its first boot in fm1-emu, at the start of its region (0x9D000), its first 0xB0
# bytes: the area's magic, records 106, 107, 187, 108, 113, 109 (106 / 107 / 108 / 113 as the FM-1's, measured on one)
SMK_VM = bytes.fromhex("""
55 aa aa 55 91 6a 20 00 0b 0b 2c 6b 70 00 01 07  04 07 0b 01 07 9f bb 40 04 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  00 40 40 00 00 00 00 00 00 00 00 00 00 00 00 00
00 ff 80 80 80 ff 80 80 80 00 02 00 02 00 02 00  02 00 02 00 02 00 02 00 02 9f c5 00 00 00 6c 40
01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  00 00 00 00 00 97 71 e0 00 06 1a 00 00 ff ff ff
ff ff ff ff ff ff ff 71 6d 20 02 a1 55 36 74 ec  79 cf ea 8b 8e 15 03 fd 9e 1f ff b8 75 61 cc 4a
fb f2 70 e2 8d ab 1f 11 80 10 43 e6 bd ff ff ff""")
ST = {0: "OFF", 1: "NO CAL", 2: "HELD", 3: "ON", 4: "LINKED", 5: "READY"}
failures = []


def check(case, ok, why):
    print(f"  {'ok  ' if ok else 'FAIL'} {case}: {why}")
    if not ok:
        failures.append(case)


def live(ms, keys, flash, usb=None):
    """one fm1-live --shot of the package from flash (left with its flash): (stdout, the host's log, [USB-MIDI out])"""
    with tempfile.TemporaryDirectory() as wd:
        (Path(wd) / "work").mkdir()
        env = dict(os.environ, FM1_BENCH_KEYS=",".join(keys), FM1_DUMPRAM=str(Path(wd) / "ram.bin"))
        args = [str(dock.live()), "--fwsc", str(FWSC), "--shot", str(ms), "--flash", str(flash)]
        if usb is not None:
            (Path(wd) / "usb.txt").write_text(";".join(usb))
            env["FM1_USB_SEND"] = "@" + str(Path(wd) / "usb.txt")
            args.append("--usb")
        r = subprocess.run(args, cwd=wd, capture_output=True, text=True, env=env)
        if r.returncode or "halt" in r.stdout + r.stderr:
            raise SystemExit(f"fm1-live: {r.stdout[-2000:]}{r.stderr[-2000:]}")
        ram = Path(wd) / "ram.bin"
        live.ram = ram.read_bytes() if ram.exists() else b""
        log = dock.read_log(live.ram) if live.ram else ""
        out = [bytes.fromhex(ln.split("usb in:")[1].replace(" ", "")) for ln in r.stdout.splitlines() if "usb in:" in ln]
        return r.stdout, log, out


def peak(out):
    return int(out.split("audio peak over the last 0.5 s: ")[1].split()[0]) if "audio peak" in out else 0


def usb_deploy(blob, t0=1500, gap=25):
    """the deploy's frames over USB at times (ms): BEGIN and each DATA twice, as the computer sends again a frame that
    was not answered (the device takes one it has again; a BEGIN again starts the same receive over); -> (FM1_USB_SEND
    entries, ms the COMMIT is in by). Sent blind, not on the answers as tools/hbdeploy.py does: 15 ms a frame left no
    margin behind the stock marker's erase. (A frame can be lost at an unlucky instant in fm1-emu: a BEGIN at 1259 ms
    on 2d988dd's build, at 1500 ms once PROG CHG moved the code, so it goes twice too)"""
    out, t = [], t0
    for i, (cmd, payload) in enumerate(hbdeploy.deploy_frames(blob)):
        if cmd == hbdeploy.COMMIT:
            t += 400
        for _ in range(2 if cmd in (hbdeploy.DATA, hbdeploy.BEGIN) else 1):
            out.append(f"{t}:{hbdeploy.frame(cmd, i, payload).hex()}")
            t += 600 if cmd == hbdeploy.BEGIN else gap
    return out, t + 3000


def committed(usb_out):
    for m in usb_out:
        r = hbdeploy.parse(m)
        if r and r[0] == hbdeploy.COMMIT:
            return hbdeploy.status(r[2])
    return "no answer"


def table(flash):
    """the deployed modules in force: [(name, flash offset, CRC ok)]"""
    best = None
    for at in DT:
        magic, seq, n, crc = struct.unpack_from("<4I", flash, at)
        if magic != 0x54444248 or n > 32 or zlib.crc32(struct.pack("<II", seq, n) + flash[at + 16:at + 16 + 16 * n]) != crc:
            continue
        if best is None or (seq - best[0]) & 0xFFFFFFFF < 0x80000000:
            best = (seq, flash[at + 16:at + 16 + 16 * n])
    out = []
    for i in range(len(best[1]) // 16 if best else 0):
        _, xip, size, crc = struct.unpack_from("<4I", best[1], 16 * i)
        off = xip - 0x02000000 + 0x4000
        h, relocs, image = hbmod.parse(flash[off:off + size])
        out.append((h["name"], off, hbmod.crc_of(flash[off:off + 76], relocs, image) == h["crc"] == crc))
    return out


def states(log, what):
    """HX's states the host logged: 'BLE' at boot, 'BLE set' from the list"""
    return [ST.get(int(v, 16), v) for v in re.findall(rf"^\s*\d+ {what} ([0-9a-f]{{8}})\s*$", log, re.M)]


def toggle(at):
    """BLUETOOTH in OPTIONS: PATCH held (HOME, past a module's own panel), K2 (SELECT) down to the list's last line
    (BLUETOOTH), SCALE twice (its page: ON), PATCH twice (OPTIONS, then the module): at .. at + 3650 ms"""
    return [f"{at}:patch", f"{at + 1800}:patch^", f"{at + 2100}:e1:40", f"{at + 2600}:scale", f"{at + 2650}:scale^",
            f"{at + 2900}:scale", f"{at + 2950}:scale^", f"{at + 3200}:patch", f"{at + 3250}:patch^",
            f"{at + 3600}:patch", f"{at + 3650}:patch^"]


def planted(src, at):
    """a copy of the flash file src with stock's VM at at"""
    f = bytearray(src.read_bytes())
    f[at:at + len(SMK_VM)] = SMK_VM
    dst = src.with_name(f"vm{at:x}.bin")
    dst.write_bytes(bytes(f))
    return dst


def built(d):
    """a test module built with tools/hbmod.py: its .dock"""
    env = dict(os.environ, JIELI_TOOLCHAIN=os.environ.get("JIELI_TOOLCHAIN", str(Path.home() / ".jieli" / "toolchain")))
    r = subprocess.run([sys.executable, str(SRC / "tools" / "hbmod.py"), str(d)], capture_output=True, text=True, cwd=SRC,
                       env=env)
    if r.returncode:
        raise SystemExit(f"hbmod {d}: {r.stdout}{r.stderr}")
    return (SRC / "build" / "modules" / f"{Path(d).name}.dock").read_bytes()


def logged(log, what):
    """the values the host's log has for '<what> <hex>', in order"""
    return [int(v, 16) for v in re.findall(rf"^\s*\d+ {what} ([0-9a-f]{{8}})\s*$", log, re.M)]


def notes(usb_out):
    return [m.hex() for m in usb_out if len(m) == 3 and m[0] & 0xE0 == 0x80]


def scintilla(flash):
    """Scintilla (HB_F_XBTN) gets the SMK's own buttons: FADER BANK makes fader 1 (CC 70) FILTER ENV's attack, not
    the cutoff, and lights its LED; KNOB BANK on a single sound opens LAYERS (page 5); > the page after it"""
    eng = SRC / "modules" / "scintilla" / "engine"
    c, exe = SRC / "build" / "sc_fields.c", SRC / "build" / "sc_fields"
    c.write_text('#include <stdio.h>\n#include <stddef.h>\n#include "sc_patch.h"\nint main(void){printf("%zu %zu\\n", '
                 "offsetof(sc_patch_t, layer[0].cutoff), offsetof(sc_patch_t, layer[0].env_f.a));}\n")
    subprocess.run(["cc", "-I", str(eng), "-o", str(exe), str(c)], check=True)
    cut, att = map(int, subprocess.run([str(exe)], capture_output=True, text=True).stdout.split())
    syms = (SRC / "build" / "modules" / "scintilla" / "module.syms").read_text()
    host = (SRC / "build" / "fm1-dock-smk37.syms").read_text() if (SRC / "build" / "fm1-dock-smk37.syms").exists() \
        else (SRC / "build" / "fm1-dock.syms").read_text()

    def at(text, name):
        return int(re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", text, re.M).group(1), 16) - dock.RAM_BASE
    pick = ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:3", "2600:scale", "2700:scale^"]   # (Scintilla, 3rd)
    tail = ["3600:a16:900", "4000:knobbank", "4100:knobbank^", "4400:>", "4500:>^"]
    got = {}
    for name, bank in (("bank", ["3200:faderbank", "3300:faderbank^"]), ("none", [])):
        _, log, _ = live(5200, pick + bank + tail, flash)
        r = live.ram
        syn, st = at(syms, "syn"), at(syms, "set")
        got[name] = dict(started="started 00000002" in log, fbank=r[at(syms, "fbank")], page=r[st + 1],
                         cut=struct.unpack_from("<i", r, syn + cut)[0], att=struct.unpack_from("<i", r, syn + att)[0],
                         led=r[at(host, "fm1_led") + 1])
    a, b = got["bank"], got["none"]
    check("scintilla xbtn", a["started"] and a["fbank"] == 1 and b["fbank"] == 0 and a["att"] != b["att"]
          and a["cut"] != b["cut"] and a["led"] == 1 and b["led"] == 0 and a["page"] == b["page"] == 6,
          f"FADER BANK: bank {a['fbank']} (LED {a['led']}), fader 1 moved FILTER ENV's attack ({b['att']} -> {a['att']}) "
          f"and not the cutoff ({a['cut']}; without it {b['cut']}); KNOB BANK then >: page {a['page']} (6)")
    # its octave is its own (OCTAVE- is its button): C3, an outer key of the host's, goes on from it (key_base)
    oct_flash = flash.with_name("oct.bin")
    oct_flash.write_bytes(flash.read_bytes())
    _, _, usb = live(4400, pick + ["3200:octave-", "3300:octave-^", "3700:k0@100", "3900:k0^"], oct_flash, usb=[])
    ns = [int(n[2:4], 16) for n in notes(usb) if n.startswith("90")]
    check("scintilla outer", ns[:1] == [36], f"OCTAVE- in Scintilla, then C3: note {ns[:1]} (36: an octave below the "
          "key's 48, as the middle keys went)")


def main():
    if not FWSC.exists():
        raise SystemExit(f"{FWSC} is missing: ./build.sh --board smk37")
    with tempfile.TemporaryDirectory() as td:
        flash = Path(td) / "flash.bin"
        print("boot")
        out, log, _ = live(1500, ["900:k12"], flash)
        check("curves", "SMK-37: the factory key curves" in log, "the unit's key curves read (USRTRIM, 0xC1000)")
        check("modules", sum("slot ok" in ln for ln in log.splitlines()) == 3, "CS-1, Scintilla and OberVave checked")
        check("no ble", not states(log, "BLE") and "BLE: no BLUETOOTH add-on" in log,
              "BLUETOOTH is an add-on: none in a new flash, nothing of HX runs")
        check("sine", peak(out) > 1000, f"a middle key plays the sine (peak {peak(out)})")
        base = flash.read_bytes()

        print("the radio's trims")
        for at in (0xBF000, 0x9D000):           # (0x9D000 last: its flash goes on to the deploys)
            fl = planted(flash, at)
            _, log, _ = live(1200, [], fl)
            again = live(1200, [], fl)[1]
            check(f"trims {at:#x}", f"BLE: the radio's trims kept, from {at:08x}" in log and "trims kept" not in again,
                  f"stock's VM at {at:#x} found, copied once ({'kept' if 'trims kept' in log else 'not found'})")
        flash.write_bytes(fl.read_bytes())

        print("keys and the extras")
        keys = ["900:k0@100", "1100:k0^", "1300:k36@60", "1500:k36^", "1700:a0:700", "2000:a0:0", "2200:a9:400",
                "2500:a9:0", "2700:a16:800", "3200:a21:300", "3600:a21:629", "3900:a20:950", "4400:a20:535"]
        _, _, usb = live(5000, keys, flash, usb=[])
        ns = notes(usb)
        check("outer", any(n.startswith("9030") for n in ns) and any(n.startswith("9054") for n in ns),
              f"C3 and C6 play notes 48 and 84 ({', '.join(n for n in ns if n[:2] in ('90', '80'))})")
        check("pads", "992c" in "".join(n[:4] for n in ns) and "9925" in "".join(n[:4] for n in ns) and
              any(n.startswith("892c") for n in ns), "the top-left pad note 44, the bottom row's second 37, channel 10")
        ccs = [m.hex() for m in usb if m[0] == 0xB0]
        check("fader", any(c.startswith("b046") for c in ccs), f"fader 1: CC 70 (last {[c for c in ccs if c.startswith('b046')][-1:]})")
        check("mod", "b0017f" in ccs and "b00100" in ccs, "the mod wheel: CC 1 to 127 and back to 0")
        bends = [m.hex() for m in usb if m[0] == 0xE0]
        check("bend", "e07f7f" in bends and bends[-1:] == ["e00040"], f"the pitch wheel: full up, then the centre ({len(bends)} bends)")

        print("the outer keys beside the middle ones")
        # LOCAL OFF (OPTIONS): the outer keys send MIDI and the sine is silent, as with a middle key
        loc = ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 3}", "2900:scale", "2950:scale^", "3200:patch", "3250:patch^"]   # (a click is lost to the list's opening)
        for name, key in (("outer", "k0"), ("middle", "k12")):
            fl = flash.with_name(f"loc{key}.bin")
            fl.write_bytes(base)
            o, _, usb = live(4600, loc + [f"3900:{key}@100"], fl, usb=[])
            on = [n for n in notes(usb) if n.startswith("90")]
            check(f"local off {name}", peak(o) < 50 and len(on) == 1, f"LOCAL OFF: {key} sends {on} and the sine stays silent (peak {peak(o)})")
        # a synth's own OCTAVE buttons (it tells its octave: hb_key0): the outer C3 follows at once, no middle key
        # played first, to the synth's own limit; then a middle C5 beside it, two octaves above
        for name, n in (("CS-1", 2), ("OBERVAVE", 4)):
            pk = ["900:patch", "1000:patch^", "1400:e1:-40", f"2300:e1:{n}", "2600:scale", "2700:scale^"]
            got = {}
            for steps in (0, -1, -2, -3, 1, 2):
                fl = flash.with_name(f"oct{n}{steps}.bin")
                fl.write_bytes(base)
                t, ks = 6000, []                # (OberVave starts late: its banks)
                for _ in range(abs(steps)):
                    b = "octave+" if steps > 0 else "octave-"
                    ks += [f"{t}:{b}", f"{t + 80}:{b}^"]
                    t += 250
                _, log, usb = live(t + 1500, pk + ks + [f"{t + 200}:k0@100", f"{t + 350}:k0^", f"{t + 700}:k24@100", f"{t + 850}:k24^"], fl, usb=[])
                got[steps] = [int(x[2:4], 16) for x in notes(usb) if x[0] == "9" and x[4:] != "00"]
            want = {k: [48 + 12 * max(k, -2), 72 + 12 * max(k, -2)] for k in got}
            check(f"octave {name}", f"started {n - 1:08x}" in log and got == want, f"C3 and C5 by OCTAVE steps: {got}")
        # LOCAL OFF under CS-1, whose OCTAVE buttons are its own: what the keys send follows them, middle and outer
        got = {}
        for steps in (0, 1):
            fl = flash.with_name(f"lo{steps}.bin")
            fl.write_bytes(base)
            live(5500, loc, fl)                 # (LOCAL OFF from the sine's list, kept)
            pk = ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:2", "2600:scale", "2700:scale^"]
            _, log, usb = live(5600, pk + (["3600:octave-", "3700:octave-^"] if steps else []) +
                               ["4200:k24@100", "4350:k24^", "4700:k0@100", "4850:k0^"], fl, usb=[])
            got[steps] = [int(x[2:4], 16) for x in notes(usb) if x[0] == "9" and x[4:] != "00"]
        check("local off octave", "started 00000001" in log and got == {0: [72, 48], 1: [60, 36]},
              f"LOCAL OFF in CS-1: C5 and C3 send {got[0]}; after its OCTAVE-: {got[1]}")
        # MIDI CH 2: the outer keys send on it too, as the middle ones
        fl = flash.with_name("ch.bin")
        fl.write_bytes(base)
        ch = ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 2}", "2900:scale", "2950:scale^", "3050:scale", "3100:scale^", "3300:patch", "3350:patch^"]
        _, _, usb = live(4700, ch + ["3900:k0@100", "4050:k0^", "4300:k12@100", "4450:k12^"], fl, usb=[])
        on = [n[:4] for n in notes(usb) if n.startswith("9")]
        check("channel", on == ["9130", "913c"], f"MIDI CH 2: C3 and a middle key both on channel 2 ({on})")

        # a synth sends its own keys on its own channel (CS-1: 1), whatever MIDI CH is: the outer keys with them
        live(5500, ch, fl)
        _, log, usb = live(5600, ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:2", "2600:scale", "2700:scale^", "4000:k24@100", "4150:k24^",
                                  "4500:k0@100", "4650:k0^"], fl, usb=[])
        on = [n[:4] for n in notes(usb) if n.startswith("9")]
        check("channel CS-1", "started 00000001" in log and on == ["9048", "9030"], f"MIDI CH 2 in CS-1: a middle key and C3 on one channel ({on})")
        # an outer key held while MIDI CH changes ends on the channel it began on
        fl2 = flash.with_name("ch2.bin")
        fl2.write_bytes(base)
        _, _, usb = live(5600, ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 2}", "2500:k0@100", "2900:scale", "2950:scale^", "3050:scale", "3100:scale^",
                                "3900:k0^", "4300:patch", "4350:patch^"], fl2, usb=[])
        ns = [n[:4] for n in notes(usb)]
        check("channel held", ns == ["9030", "8030"], f"C3 held while MIDI CH goes to 2: {ns}")

        print("the outer keys into a synth's own entries (tests/modules/keytap)")
        kt = flash.with_name("kt.bin")
        sel = lambda name: [f"900:{hbdeploy.frame(hbdeploy.SELECT, 7, hbdeploy.name24(name)).hex()}"]   # (over USB)
        docks = [built(SRC / "tests" / "modules" / d) for d in ("keytap", "keytapask")]
        ktbase = {}
        for name, pre in (("", []), (" MIDI CH 2", ch)):   # (MIDI CH set from the sine's list, then the two deployed)
            kt.write_bytes(base)
            if pre:
                live(5500, pre, kt)
            for d, blob in zip(("keytap", "keytapask"), docks):
                send, ms = usb_deploy(blob)
                _, _, usb = live(ms, [], kt, usb=send)
                check(f"deploy {d}{name}", committed(usb) == "done", f"COMMIT {committed(usb)}")
            ktbase[name] = kt.read_bytes()
        # a synth with no keys of its own: C3 as the middle keys, into its note() on channel 1, whatever MIDI CH (out
        # on MIDI CH's)
        for name, c in (("", "0"), (" MIDI CH 2", "1")):
            kt.write_bytes(ktbase[name])
            _, log, usb = live(3600, ["2000:k0@100", "2200:k0^", "2600:k12@100", "2800:k12^"], kt, usb=sel("KEYTAP"))
            got = logged(log, "keytap note"), logged(log, "keytap midi")
            out = [n[:4] for n in notes(usb) if n.startswith("9")]
            check(f"outer note(){name}", "started 00000004" in log and got == ([0x30, 0x3C], [])
                  and out == [f"9{c}30", f"9{c}3c"],
                  f"C3 and F3 into KEYTAP's note() as ch << 8 | key: {[hex(x) for x in got[0]]}, into its midi(): "
                  f"{[hex(x) for x in got[1]]}; out {out}")
        # a synth that plays its own keys and asks for their notes, and does not tell its octave: C3 goes on from the
        # note its key asked for (OCTAVE+ in it: F3 asks for 65, C3 plays 60)
        kt.write_bytes(ktbase[""])
        _, log, usb = live(4000, ["1800:octave+", "1900:octave+^", "2300:k12@100", "2500:k12^", "2900:k0@100", "3100:k0^"], kt,
                           usb=sel("KEYTAP2"))
        got = logged(log, "keytap key"), logged(log, "keytap midi")
        check("outer asked octave", "started 00000005" in log and got == ([0x48], [0x903C]),
              f"OCTAVE+ in KEYTAP2: F3 asked {[hex(x) for x in got[0]]}, C3 into its midi() {[hex(x) for x in got[1]]} "
              "(0x903c: note 60)")

        print("the pads (OPTIONS, PADS)")
        def pads(name, clicks, ev, ms=6200):
            """PADS `clicks` on from NOTES (K2... SCALE), then the events; -> the notes out, and the sine's peak"""
            fl = flash.with_name(f"pad{name}.bin")
            fl.write_bytes(base)
            o = ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 8}"]
            for i in range(clicks):
                o += [f"{2900 + 120 * i}:scale", f"{2950 + 120 * i}:scale^"]
            o += ["3900:patch", "3950:patch^"]
            out_, _, usb = live(ms, o + ev, fl, usb=[])
            return [n for n in notes(usb)], peak(out_)
        hit = lambda a, t, t2: [f"{t}:a{a}:700", f"{t2}:a{a}:0"]
        on = lambda ns: [(n[1], int(n[2:4], 16)) for n in ns if n[0] == "9" and n[4:] != "00"]
        off = lambda ns: [(n[1], int(n[2:4], 16)) for n in ns if n[0] == "8"]
        ns, _ = pads("notes", 0, hit(8, 4300, 4600))
        check("pads notes", on(ns) == [("9", 36)] and off(ns) == [("9", 36)], f"NOTES, as before: the bottom left pad: {ns}")
        ns, pk = pads("off", 1, hit(8, 4300, 6100))
        check("pads off", ns == [] and pk < 50, f"OFF: nothing sent, nothing sounds ({ns}, peak {pk})")
        ns, _ = pads("c", 2, hit(8, 4300, 4600) + hit(13, 5000, 5300) + hit(4, 5600, 5900))
        check("pads chords", on(ns) == [("0", x) for x in (48, 52, 55, 57, 60, 64, 55, 59, 62, 65)] and sorted(off(ns)) == sorted(on(ns)),
              f"CHORDS C: C (48 52 55), the 6th Am (57 60 64), the top row's 5th G7 (55 59 62 65): {[x for _, x in on(ns)]}, all let go")
        ns, _ = pads("d", 4, hit(8, 4300, 4600))
        check("pads key", on(ns) == [("0", 50), ("0", 54), ("0", 57)], f"CHORDS D: D F# A ({[x for _, x in on(ns)]})")
        # two pads that share notes (C: 48 52 55; Em: 52 55 59): every note-on has its note-off, the shared ones sound until
        # the second pad is let go
        ns, _ = pads("share", 2, ["4300:a8:700", "4700:a10:700", "5100:a8:0", "5600:a10:0"])
        seq = [(n[0], int(n[2:4], 16)) for n in ns]
        up1 = seq.index(("8", 48))
        check("pads shared", all(seq.count(("9", x)) == seq.count(("8", x)) for x in (48, 52, 55, 59)) and seq.count(("9", 52)) == 2
              and seq[up1:].count(("8", 52)) == 1 and seq[-1][0] == "8" and {x for _, x in seq[up1 + 1:]} == {52, 55, 59},
              f"C then Em, C let go first: {' '.join(a + ':' + str(b) for a, b in seq)}")
        # a chord held while MIDI CH changes ends on the channel it began on; with LOCAL OFF it sounds nothing here
        fl = flash.with_name("padch.bin")
        fl.write_bytes(base)
        opt = ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 8}", "2900:scale", "2950:scale^", "3050:scale", "3100:scale^", "3900:patch", "3950:patch^"]
        live(5200, opt, fl)
        kept = fl.read_bytes()
        _, _, usb = live(5600, ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 2}", "2400:a8:700", "2900:scale", "2950:scale^", "3050:scale", "3100:scale^",
                                "3900:a8:0", "4300:patch", "4350:patch^"], fl, usb=[])
        ns = [n[:4] for n in notes(usb)]
        check("pads held", sorted(ns) == sorted(["9030", "9034", "9037", "8030", "8034", "8037"]), f"a chord held while MIDI CH goes to 2: {ns}")
        fl.write_bytes(kept)
        live(5500, loc, fl)
        o, _, usb = live(3000, ["1500:a8:700"], fl, usb=[])
        check("pads local off", len([n for n in notes(usb) if n[0] == "9"]) == 3 and peak(o) < 50, f"LOCAL OFF: the chord goes out, the sine is silent (peak {peak(o)})")
        # in a synth with its own octave the chords follow it
        fl = flash.with_name("padoct.bin")
        fl.write_bytes(base)
        live(5200, ["900:patch", "1000:patch^", f"1400:e1:{1 + 4 + 8}", "2900:scale", "2950:scale^", "3050:scale", "3100:scale^", "3900:patch", "3950:patch^"], fl)
        _, log, usb = live(5600, ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:2", "2600:scale", "2700:scale^", "3600:octave-", "3700:octave-^",
                                  "4300:a8:700", "4700:a8:0"], fl, usb=[])
        check("pads octave", "started 00000001" in log and on(notes(usb)) == [("0", 36), ("0", 40), ("0", 43)],
              f"kept over a restart; CS-1 an octave down: the C chord an octave down ({on(notes(usb))})")

        print("CS-1's velocity")
        pick = ["900:patch", "1000:patch^", "1400:e1:2", "1900:scale", "2000:scale^"]
        fl = flash.with_name("vel.bin")         # (a pick is kept as the module starts: the runs after start as before)
        fl.write_bytes(base)
        soft = peak(live(2900, pick + ["2400:k12@15"], fl)[0])
        fl.write_bytes(base)
        hard = peak(live(2900, pick + ["2400:k12@127"], fl)[0])
        check("velocity", hard > soft * 1.3 > 0, f"a hard key louder than a soft one ({hard} > {soft})")

        print("Scintilla's SMK buttons")
        fl = flash.with_name("sc.bin")          # (its pick is kept: the deploys below start from the sine, as before)
        fl.write_bytes(flash.read_bytes())
        scintilla(fl)

        print("deploys over USB")
        f = bytearray(flash.read_bytes())
        f[STOCKTAG + 0xFF8:STOCKTAG + 0x1000] = b"usrdata\0"      # the stock firmware's mapping marker
        flash.write_bytes(bytes(f))
        before = flash.read_bytes()
        for name, area in (("fm1sid.dock", AREA1), ("amb.dock", AREA2)):
            send, ms = usb_deploy((SRC / "docs" / "modules" / name).read_bytes())
            _, _, usb = live(ms, [], flash, usb=send)
            st = committed(usb)
            t = table(flash.read_bytes())
            mine = [e for e in t if e[0] == hbmod.parse((SRC / "docs" / "modules" / name).read_bytes())[0]["name"]]
            check(name, st == "done" and mine and mine[0][2] and area[0] <= mine[0][1] < area[1],
                  f"COMMIT {st}, at {mine[0][1]:#x} ({'area 1' if area == AREA1 else 'area 2'})" if mine else f"COMMIT {st}")
        after = flash.read_bytes()
        check("marker", after[STOCKTAG:STOCKTAG + 0x1000] == b"\xff" * 0x1000,
              "the stock mapping's marker sector erased before USRFLASH was written")
        check("protected", all(before[lo:hi] == after[lo:hi] == base[lo:hi] for lo, hi in PROTECTED),
              "the head, BTIF + calibration, the stock resources and key_mac unchanged")
        out, log, _ = live(9000, ["900:patch", "2700:patch^", "3000:e1:-40", "3900:e1:5", "4500:scale", "4600:scale^"],
                           flash)                # (the list: the sine, CS-1, Scintilla, OberVave, FM-1 SID, AMB-1, BLUETOOTH)
        check("both", sum(n in log for n in ("FM-1 SID", "AMB-1")) == 2 and "started 00000005" in log and peak(out) > 100
              and not states(log, "BLE set"),
              f"FM-1 SID and AMB-1 in the list; AMB-1 from the second area plays (peak {peak(out)})")

        print("BLE-MIDI")
        gone = after[0x9D000:0x9D000 + len(SMK_VM)] != SMK_VM
        send, ms = usb_deploy(BLE_DOCK.read_bytes())               # (added as the page adds it: the unit restarts)
        _, _, usb = live(ms, [], flash, usb=send)
        st = committed(usb)
        _, log, _ = live(1500, [], flash)
        check("ble", st == "done" and states(log, "BLE") == ["OFF"],
              f"BLUETOOTH added over USB (COMMIT {st}): HX checked, BLUETOOTH {states(log, 'BLE')}")
        out, log, _ = live(7000, toggle(900) + ["4800:k12", "5500:k12^"], flash)   # (written as the list is left)
        check("ble on", gone and states(log, "BLE set") == ["ON"] and peak(out) > 100,
              f"stock's VM written over ({gone}); BLUETOOTH ON from the list: {states(log, 'BLE set')} (the radio's "
              f"start-up ran, from the copy); the module plays on (peak {peak(out)})")
        out, log, _ = live(5000, [], flash)
        check("ble boot", states(log, "BLE") == ["ON"], f"after a reboot: {states(log, 'BLE')} from boot")

        print("rescue")
        _, _, usb = live(2500, ["0:octave-", "2400:octave-^"], flash, usb=[f"1800:{HS_QUERY}"])
        ids = [hbdeploy.unpack7(m[1:-1])[6:33].rstrip(b"\0").decode("latin-1") for m in usb
               if m[:1] == b"\xf0" and len(hbdeploy.unpack7(m[1:-1])) == 34]
        check("rescue", "SMK-37 Pro_000" in ids, f"OCTAVE- at power-on: the USB rescue, answering as {ids}")
    print("smk tests " + ("FAILED: " + ", ".join(failures) if failures else "passed"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
