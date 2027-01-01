#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build a fm1-dock module (firmware/dock/hb_module.h) into a .dock file, and move one.

  tools/hbmod.py modules/sine [modules/sid ...]     -> build/modules/<dir>.dock
  tools/hbmod.py --info build/modules/sine.dock
  tools/hbmod.py probes/timing.c                     -> build/probes/timing.dock (tools/probe.py)
  tools/hbmod.py --pack NAME DATA.bin [--version N] [-o OUT.dock]
                                                     a data pack (hb_module.h "Data packs") -> build/modules/<name>.dock

A module is a directory of C / C++ files (*.c, *.cc), and module.cfg: `name =`, `version =`,
`cflags =`, `cflags FILE =` more for one of its files (after cflags; FILE as in `sources`, or a file of the
directory: DUB-1's engine -O2, its UI -Os, as DUB-1 builds them), `cxxflags =` (C++ only), `sources =` for files
elsewhere (relative to the directory),
`includes =` directories for -I (relative to the directory; a module may live outside fm1-dock's tree, as
FM-1 SID's fm1-dock/ does in its own repository),
`parts = DIR:CH ...` for a pack (modules/lib/pack.c: modules/band's `ensemble:1 arp2600:2 minipops:10`, each part
built from its own module.cfg),
`libs =` toolchain libraries (`m c` for libm and libc), `kind = probe` for a probe (hb_module.h,
"Probes": probes/probe.ld, flag HB_F_PROBE; a single .c file is a probe by itself). Every module also gets
modules/lib/hb_lib.c (memcpy, memset, ...) and the toolchain's compiler_rt (division, 64-bit and
soft-float helpers): it links against nothing of the host's.

Relocation: the module is linked twice (modules/module.ld at BASE_A and at BASE_B) and the two
images compared. A word that differs by exactly BASE_B - BASE_A holds a module address: it is
a relocation. Any other difference (an address split over two instructions, a layout that
depends on the base) fails the build. BASE_B - BASE_A has a zero low byte and a non-zero second
byte, so every relocated word starts one byte before its first differing byte.

File layout (and slot layout in flash): hb_file_t (80 B), n_relocs u32 offsets, 0xFF up to the
next 256-byte boundary, the image. `base` is where the image runs; move() relocates it.
"""
import argparse
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build  # noqa: E402  (the toolchain runner, tc / tc_all)

SRC = build.SRC
MODS = SRC / "modules"
OUTDIR = SRC / "build" / "modules"
BASE_A = 0x02200000
BASE_B = 0x02211100
DELTA = BASE_B - BASE_A
HB_MAGIC = 0x52425248
HB_ABI = 2
HDR = struct.Struct("<III24sIIIIIIIIIII")      # hb_file_t, 80 bytes
assert HDR.size == 80
MOD_RAM, MOD_RAM_SIZE = 0x01C30000, 0x44000
MOD_RT, MOD_RT_SIZE = 0x01C04000, 0x4000
PROBE_RAM, PROBE_RAM_SIZE, PROBE_FILE = 0x01C60000, 0x14000, 0x30000
HB_F_PROBE = 0x100
HB_F_DRAW_MIDI = 0x80                           # in the descriptor (hb_module.h), as the module says it
HB_F_FX = 0x800                                 # an effect (hb_module.h "Effects"): kind = effect, modules/fx.ld
HB_F_BLE = 0x2000                               # BLUETOOTH (hb_module.h "BLUETOOTH"): kind = ble, modules/ble.ld
BLE_RAM, BLE_RAM_SIZE, BLE_RT, BLE_RT_SIZE = 0x01C18000, 0x2000, 0x01C03F00, 0x100
HB_F_MIRROR = 0x4000                            # BIG SCREEN (hb_module.h "BIG SCREEN"): kind = mirror, modules/mirror.ld
MI_RAM, MI_RAM_SIZE = 0x01C17800, 0x800
HB_F_STAGE = 0x8000                             # an input stage (hb_module.h "Input stages"): kind = stage, modules/stage.ld
ST_RAM, ST_RAM_SIZE = 0x01C17400, 0x400
HB_F_ALONG = 0x10000                            # its RAM can move (a third link, RAM_DELTA apart): it may run beside the
ALONG_RAM, ALONG_RAM_SIZE = 0x01C2B400, 0x4C00  # synth, in the small-module area (reserved: its RAM's page << 16 | the count
RAM_DELTA = 0x1100                              # of RAM relocations, listed after the flash ones). HBMOD_ALONG=1 to build it
HB_F_PACK = 0x1000                              # a data pack (hb_module.h "Data packs"): data only, found by name
PACK_MAX = MOD_RAM_SIZE                         # a .dock is received into the module RAM: a pack's file up to 272 KiB
FX_RAM, FX_RAM_SIZE = 0x01C1A000, 0x6000
PROBES = SRC / "probes"
CFLAGS = ["-O2", "-ffunction-sections", "-fdata-sections", "-fno-builtin", "-ffreestanding", "-Wall",
          "-Wno-unused-function", "-Ifirmware/dock", "-Imodules/lib"]
FIELDS = ("magic", "abi", "flags", "name", "version", "code_size", "data_size", "bss_size", "rt_size",
          "worst_cycles", "desc", "base", "n_relocs", "reserved", "crc")


def image_offset(n_relocs):
    return (HDR.size + 4 * n_relocs + 255) & ~255


def n_ram(h):
    return h["reserved"] & 0xFFFF if h["flags"] & HB_F_ALONG else 0


def ram_base(h):
    return 0x01C00000 + ((h["reserved"] >> 16) << 8) if h["flags"] & HB_F_ALONG else MOD_RAM


def parse(blob):
    """header, relocations (flash ones, then RAM ones for HB_F_ALONG: n_ram(h) of them), image"""
    h = dict(zip(FIELDS, HDR.unpack_from(blob)))
    h["name"] = h["name"].split(b"\0")[0].decode()
    if h["magic"] != HB_MAGIC:
        raise ValueError("not a fm1-dock module (magic)")
    nr = h["n_relocs"] + n_ram(h)
    io = image_offset(nr)
    relocs = list(struct.unpack_from(f"<{nr}I", blob, HDR.size))
    size = h["code_size"] + h["data_size"] + h["rt_size"]
    image = blob[io:io + size]
    if len(image) != size:
        raise ValueError("truncated")
    return h, relocs, image


def crc_of(head76, relocs, image):
    return zlib.crc32(head76 + struct.pack(f"<{len(relocs)}I", *relocs) + image) & 0xFFFFFFFF


def pack(h, relocs, image):
    vals = [h[f] if f != "name" else h["name"].encode()[:23] for f in FIELDS]
    vals[-1] = 0
    head = HDR.pack(*vals)
    h["crc"] = crc_of(head[:76], relocs, image)
    head = head[:76] + struct.pack("<I", h["crc"])
    body = head + struct.pack(f"<{len(relocs)}I", *relocs)
    return body + b"\xff" * (image_offset(len(relocs)) - len(body)) + image


def move_ram(blob, ram):
    """an HB_F_ALONG module with its RAM (.data, .bss) at `ram` instead"""
    h, relocs, image = parse(blob)
    if not h["flags"] & HB_F_ALONG or ram & 0xFF or not 0x01C00000 <= ram < 0x01C80000:
        raise ValueError("its RAM cannot move there")
    d = (ram - ram_base(h)) & 0xFFFFFFFF
    img = bytearray(image)
    for o in relocs[h["n_relocs"]:]:
        (w,) = struct.unpack_from("<I", img, o)
        struct.pack_into("<I", img, o, (w + d) & 0xFFFFFFFF)
    h["reserved"] = ((ram - 0x01C00000) >> 8) << 16 | n_ram(h)
    return pack(h, relocs, bytes(img))


def move(blob, at):
    """the module, its header at XIP address `at`, relocated to run there"""
    h, relocs, image = parse(blob)
    new_base = at + image_offset(len(relocs))
    d = (new_base - h["base"]) & 0xFFFFFFFF
    img = bytearray(image)
    for o in relocs[:h["n_relocs"]]:
        (w,) = struct.unpack_from("<I", img, o)
        struct.pack_into("<I", img, o, (w + d) & 0xFFFFFFFF)
    h["base"] = new_base
    return pack(h, relocs, bytes(img))


def find_relocs(a, b, delta=DELTA):
    if len(a) != len(b):
        raise SystemExit(f"hbmod: the two links differ in size ({len(a)} / {len(b)}): the layout depends on the base")
    relocs, i = [], 0
    while i < len(a):
        if a[i] == b[i]:
            i += 1
            continue
        s = i - 1                                # DELTA's low byte is 0: the word starts a byte before
        wa = struct.unpack_from("<I", a, s)[0] if s >= 0 and s + 4 <= len(a) else None
        wb = struct.unpack_from("<I", b, s)[0] if wa is not None else None
        if wa is None or (wb - wa) & 0xFFFFFFFF != delta:
            ctx = a[max(0, i - 8):i + 8].hex()
            raise SystemExit(f"hbmod: image offset {i:#x} changes with the base, but not by {delta:#x} "
                             f"(an address split over instructions?): {ctx}")
        relocs.append(s)
        i = s + 4
    return relocs


def read_cfg(d):
    cfg = {"name": d.name.upper(), "version": "1", "cflags": "", "cxxflags": "", "sources": "", "includes": "", "libs": "",
           "kind": "module"}
    if d.is_file():                             # a single .c: a probe (its own flags: /* hbmod-cflags: ... */)
        cfg.update(name=d.stem.upper(), kind="probe")
        m = re.search(r"hbmod-cflags:\s*(.+?)\s*\*/", d.read_text())
        if m:
            cfg["cflags"] = m.group(1)
        return cfg
    p = d / "module.cfg"
    if p.exists():
        for ln in p.read_text().splitlines():
            ln = ln.split("#", 1)[0].strip()
            if "=" in ln:
                k, v = (x.strip() for x in ln.split("=", 1))
                cfg[k] = v
    return cfg


def symbols(syms):
    return {ln.split()[-1]: int(ln.split()[0], 16) for ln in syms.splitlines()
            if re.match(r"^[0-9a-f]{8} ", ln) and len(ln.split()) >= 3}


def link(objs, out, base, libs=(), probe=False, fx=False, ble=False, mi=False, stg=False, ram=None):
    tag = f"{base:08x}" + (f"_{ram:08x}" if ram else "")
    ld = out / f"module_{tag}.ld"
    text = (PROBES / "probe.ld" if probe else MODS / ("ble.ld" if ble else "mirror.ld" if mi else "stage.ld" if stg else "fx.ld" if fx else "module.ld")).read_text().replace("@BASE@", f"{base:#010x}")
    if ram:                                     # (a module's RAM elsewhere: the third link, for HB_F_ALONG)
        text = text.replace(f"ORIGIN = {MOD_RAM:#010X}".replace("0X", "0x"), f"ORIGIN = {ram:#010x}")
        if f"ORIGIN = {ram:#010x}" not in text:
            raise SystemExit("hbmod: module.ld's MRAM origin not found")
    ld.write_text(text)
    elf = out / f"module_{tag}.elf"
    tc_root = build.toolchain()
    paths = []
    for name in (*libs, "compiler_rt"):
        rel = f"pi32v2/lib/lib{name}.a"
        if not (tc_root / rel).exists():
            raise SystemExit(f"hbmod: no {rel} in the toolchain")
        # (the toolchain is mounted at /opt/jieli in Docker: pass it by that path or the host's)
        paths.append(f"/opt/jieli/{rel}" if build.use_docker() else str(tc_root / rel))
    build.tc("pi32v2/bin/ld", "--gc-sections", "-e", "hb_module", "-T", ld, *objs,
             "--start-group", *paths, "--end-group", "-o", elf)
    names = [f"{s}.{tag}.bin" for s in ("text", "data", "rt")]
    for n in names:
        (out / n).unlink(missing_ok=True)
    _, hdrs, syms = build.tc_all(
        ("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, out / names[0]),
        ("common/bin/objdump", "-h", elf),
        ("common/bin/objdump", "-t", elf))
    # .data and .ram_text only when they hold something: the toolchain's objcopy fails now and then on a section of
    # nothing (in Docker on a Mac, one run in three: "error :No such file or directory"), and its file is not needed
    size = {m[1]: int(m[2], 16) for m in re.finditer(r"^\s*\d+\s+(\.\S+)\s+([0-9a-fA-F]+)", hdrs, re.M)}
    rest = [("common/bin/objcopy", "-O", "binary", "-j", s, elf, out / n)
            for s, n in ((".data", names[1]), (".ram_text", names[2])) if size.get(s)]
    if rest:
        build.tc_all(*rest)
    sym = symbols(syms)
    parts = [(out / n).read_bytes() if (out / n).exists() else b"" for n in names]
    if len(parts[0]) != sym["_hb_text_end"] - base:
        raise SystemExit("hbmod: .text is not where module.ld puts it")
    img = bytearray(parts[0])
    for name, blob in (("_hb_data_load", parts[1]), ("_hb_rt_load", parts[2])):
        if blob:
            lma = sym[name] - base
            if lma < len(img):
                raise SystemExit(f"hbmod: {name} overlaps the image")
            img += b"\xff" * (lma - len(img)) + blob
    if "hb_module" not in sym:
        raise SystemExit("hbmod: no hb_module descriptor (HB_DESC)")
    return elf, bytes(img), sym, syms, sym["hb_module"] - base, [len(p) for p in parts]


def inc_flag(p):
    """-I's directory as the toolchain sees it: relative to SRC inside it (Docker mounts SRC at /work), else
    absolute (a directory of another repository: HB_MOUNT mounts it at the same path)"""
    p = Path(p).resolve()
    return f"-I{p.relative_to(SRC) if p.is_relative_to(SRC) else p}"


def pack_parts(d, cfg, out):
    """A pack (module.cfg `parts = ensemble:1 arp2600:2 minipops:10`): each part is a module directory of modules/
    and the MIDI channel it answers on. Its files build with its own module.cfg's flags, the one with its descriptor
    (HB_DESC) with -DHB_PART=pack_<dir>, so the descriptor is a plain symbol; modules/lib/pack.c is the module, and
    pack_parts.h (in the build directory) tells it the parts. Returns the files, their flags and the parts' libs."""
    srcs, own, libs, rows, names = [], {}, [], [], []
    for item in cfg["parts"].split():
        pdir, _, ch = item.partition(":")
        if not ch.isdigit() or not 1 <= int(ch) <= 16:
            raise SystemExit(f"hbmod: {d.name}: parts: {item}? (a directory of modules/ and its channel 1..16)")
        pd = (d / pdir).resolve() if (d / pdir).is_dir() else MODS / pdir
        pc = read_cfg(pd)
        if pc["kind"] != "module" or pc.get("parts"):
            raise SystemExit(f"hbmod: {d.name}: part {pdir} is not a synth")
        files = sorted([*pd.glob("*.c"), *pd.glob("*.cc")]) + [(pd / s).resolve() for s in pc["sources"].split()]
        per = {(pd / k.split(None, 1)[1]).resolve(): v.split() for k, v in pc.items() if k.startswith("cflags ")}
        base = [inc_flag(pd), *[inc_flag(pd / i) for i in pc["includes"].split()], *pc["cflags"].split()]
        sym = "pack_" + re.sub(r"\W", "_", pd.name)
        found = 0
        for f in files:
            fl = base + per.get(f, [])
            if f.suffix == ".c" and re.search(r"^\s*HB_DESC\b", f.read_text(errors="replace"), re.M):
                fl = fl + [f"-DHB_PART={sym}"]
                found += 1
            own[f] = fl
        if found != 1:
            raise SystemExit(f"hbmod: {d.name}: part {pdir} has {found} descriptors (HB_DESC)")
        srcs += files
        libs += pc["libs"].split()
        rows.append(f"X({sym}, {int(ch) - 1})")
        names.append(f"{pc['name']} {ch}")
    if not 1 <= len(rows) <= 8:
        raise SystemExit(f"hbmod: {d.name}: a pack has 1..8 parts")
    hdr = (f"/* {d.name}/module.cfg (tools/hbmod.py): do not edit */\n#define PACK_NAME \"{cfg['name']}\"\n"
           f"#define PACK_SAYS \"{cfg['name'].lower()}: {', '.join(names)}\"\n#define PACK_PARTS {' '.join(rows)}\n")
    h = out / "pack_parts.h"
    if not h.exists() or h.read_text() != hdr:
        h.write_text(hdr)
    pack_c = MODS / "lib" / "pack.c"
    if not (d / "pack.c").exists():
        srcs.append(pack_c)
        srcs.append(MODS / "lib" / "tracker.c")   # (its tracker: modules/lib/tracker.c)
    return srcs, own, libs


def build_module(d):
    d = Path(d).resolve()
    cfg = read_cfg(d)
    probe = cfg["kind"] == "probe"
    fx = cfg["kind"] == "effect"
    ble = cfg["kind"] == "ble"
    mi = cfg["kind"] == "mirror"
    stg = cfg["kind"] == "stage"
    if cfg["kind"] not in ("module", "probe", "effect", "ble", "mirror", "stage"):
        raise SystemExit(f"hbmod: {d.name}: kind = {cfg['kind']}? (module, effect, ble, mirror, stage or probe)")
    outdir = SRC / "build" / "probes" if probe else OUTDIR
    out = outdir / (d.stem if d.is_file() else d.name)
    out.mkdir(parents=True, exist_ok=True)
    srcs = [d] if d.is_file() else sorted([*d.glob("*.c"), *d.glob("*.cc")])
    base_dir = d.parent if d.is_file() else d
    srcs = srcs + [(base_dir / s).resolve() for s in cfg["sources"].split()] + [MODS / "lib" / "hb_lib.c"]
    flags = [*CFLAGS, inc_flag(base_dir), *[inc_flag(base_dir / i) for i in cfg["includes"].split()], "-Iprobes",
             *cfg["cflags"].split()]
    if cfg["libs"].split():                     # libc / libm: their headers too
        inc = "/opt/jieli/pi32v2/include" if build.use_docker() else str(build.toolchain() / "pi32v2/include")
        flags += ["-isystem", inc]
    # (object names from the path below the module, so resid/sid.cc and sid.c do not collide; a file
    # outside it by its path from the nearest directory above the module that holds it: ../src/sid.c
    # and ../ext/resid-0.16/sid.cc neither, nor ../../src/sid.c from a module one level deeper)
    def oname(s):
        if s.is_relative_to(base_dir):
            return "_".join(s.relative_to(base_dir).with_suffix("").parts)
        for up, anc in enumerate(base_dir.parents, 1):
            if s.is_relative_to(anc):
                return "up" * up + "_" + "_".join(s.relative_to(anc).with_suffix("").parts).replace(".", "_")
        return s.stem
    objs = [out / (oname(s) + ".o") for s in srcs]
    own = {(base_dir / k.split(None, 1)[1]).resolve(): v.split() for k, v in cfg.items() if k.startswith("cflags ")}
    for f in own:
        if f not in srcs:
            raise SystemExit(f"hbmod: module.cfg: cflags for {f}, not one of the module's files")
    libs = cfg["libs"].split()
    if cfg.get("parts"):                        # a pack: its parts' files, each with its part's own flags
        psrcs, pown, plibs = pack_parts(d, cfg, out)
        srcs += psrcs
        objs += [out / (oname(s) + ".o") for s in psrcs]
        own.update(pown)
        libs += [x for x in plibs if x not in libs]
        flags += [inc_flag(out)]                     # (pack_parts.h)
    build.tc_all(*[("cxx", *flags, *cfg["cxxflags"].split(), *own.get(s, []), "-c", s, "-o", o) if s.suffix == ".cc"
                   else ("cc", *flags, *own.get(s, []), "-c", s, "-o", o) for s, o in zip(srcs, objs)])
    elf_a, img_a, sym, syms, desc, (code, data, rt) = link(objs, out, BASE_A, libs, probe, fx, ble, mi, stg)
    _, img_b, _, _, desc_b, _ = link(objs, out, BASE_B, libs, probe, fx, ble, mi, stg)
    if any(n in sym for n in ("__init_array_start", "__ctors_start")) or ".init_array" in build.tc(
            "common/bin/objdump", "-h", elf_a):
        raise SystemExit("hbmod: static constructors (.init_array): a module has nobody to run them; "
                         "construct in init() (placement new)")
    relocs = find_relocs(img_a, img_b)
    errors = []
    if desc != 0 or desc_b != 0:
        errors.append(f"the descriptor is at {desc:#x}, not at the start of the image")
    ram, ram_size = (PROBE_RAM, PROBE_RAM_SIZE) if probe else (FX_RAM, FX_RAM_SIZE) if fx else \
        (BLE_RAM, BLE_RAM_SIZE) if ble else (MI_RAM, MI_RAM_SIZE) if mi else (ST_RAM, ST_RAM_SIZE) if stg else (MOD_RAM, MOD_RAM_SIZE)
    if (fx or mi or stg) and rt:
        errors.append(f"{'an effect' if fx else 'BIG SCREEN' if mi else 'an input stage'} has no .ram_text")
    if sym["_hb_data_start"] != ram:
        errors.append(".data does not start the module RAM")
    if sym["_hb_rt_start"] != (BLE_RT if ble else MOD_RT):
        errors.append(".ram_text does not start the module RAM text")
    ram_end = sym["_hb_bss_end"]
    if ram_end - ram > ram_size:
        errors.append(f"RAM {ram_end - ram} B > {ram_size}")
    if probe and image_offset(len(relocs)) + len(img_a) > PROBE_FILE:
        errors.append(f"a probe's file may be {PROBE_FILE} B")
    if rt > (BLE_RT_SIZE if ble else MOD_RT_SIZE):
        errors.append(f".ram_text {rt} B > {BLE_RT_SIZE if ble else MOD_RT_SIZE}")
    dis = build.tc("common/bin/objdump", "-d", elf_a)
    (out / "module.dis").write_text(dis)
    (out / "module.syms").write_text(syms)      # (its statics' addresses in the module RAM: tests read a RAM dump)
    for ln in dis.splitlines():                 # as the host: nothing may call or load the chip ROM
        mm = build.LINE.match(ln)
        if mm:
            for v in re.findall(r"= (-?\d+) <", mm.group(3)):
                if 0xFFC00000 <= (int(v) & 0xFFFFFFFF) < 0xFFD00000:
                    errors.append(f"reference to ROM address {int(v) & 0xFFFFFFFF:#010x}")
    for e in errors:
        print(f"  FAIL  {d.name}: {e}")
    if errors:
        raise SystemExit("hbmod: checks failed")
    # (RAM addresses are fixed, HB_MOD_RAM: only flash addresses are relocated, in .data's image too; but a small
    # module's RAM may move as well, HB_F_ALONG: linked a third time with its RAM RAM_DELTA up, the words that differ)
    ram_relocs, along = [], False
    import os
    if os.environ.get("HBMOD_ALONG") == "1" and cfg["kind"] == "module" and not rt and ram_end - ram <= ALONG_RAM_SIZE:
        _, img_c, _, _, _, _ = link(objs, out, BASE_A, libs, ram=MOD_RAM + RAM_DELTA)
        ram_relocs = find_relocs(img_a, img_c, RAM_DELTA)
        if set(ram_relocs) & set(relocs):
            raise SystemExit("hbmod: a word moves with both the flash and the RAM")
        along = True
    h = {"magic": HB_MAGIC, "abi": HB_ABI, "flags": HB_F_PROBE if probe else HB_F_FX if fx else HB_F_BLE if ble else HB_F_MIRROR if mi else HB_F_STAGE if stg else 0, "name": cfg["name"],
         "version": int(cfg["version"]), "code_size": code, "data_size": data, "bss_size": ram_end - ram - data,
         "rt_size": rt, "worst_cycles": 0, "desc": desc, "base": BASE_A, "n_relocs": len(relocs), "reserved": 0, "crc": 0}
    if along:
        h["flags"] |= HB_F_ALONG
        h["reserved"] = ((MOD_RAM - 0x01C00000) >> 8) << 16 | len(ram_relocs)
    blob = pack(h, relocs + ram_relocs, img_a)
    path = outdir / f"{out.name}.dock"
    path.write_bytes(blob)
    print(f"{cfg['kind']} {cfg['name']:<10} {path.relative_to(SRC)}: code {code} B, data {data} B, bss {h['bss_size']} B, "
          f"ram_text {rt} B, {len(relocs)} relocs" + (f", {len(ram_relocs)} RAM relocs (ALONG)" if along else "")
          + f", crc {h['crc']:08x}")
    if cfg["kind"] == "module" and draw_waits(img_a):
        print(f"  warning: {cfg['name']}: MIDI notes wait while it draws (no HB_F_DRAW_MIDI): see docs/RESPONSIVE.md and measure it, tests/midi_late_test.py")
    if soft_floats(dis):                         # (FM-106's tape effect ran so: over a block's time, and the host stopped it)
        print(f"  warning: {cfg['name']}: float maths in software, slow in render(): cflags = -mcpu=r3 -mfprev1 -ffp-contract=off (the FPU)")
    return path


def soft_floats(dis):
    """The module's own functions that call float maths done in software (not libm's: it is built so)."""
    fn, found = "", set()
    for line in dis.splitlines():
        m = re.match(r"([A-Za-z_.$][\w.$]*):\s*$", line)
        if m:
            fn = m[1]
        elif "call" in line and re.search(r"\b__(add|sub|mul|div)sf3\b", line) and not fn.startswith("__"):
            found.add(fn)
    return sorted(found)


def draw_waits(image):
    """a module that draws and has not said its MIDI is safe meanwhile (hb_module.h HB_F_DRAW_MIDI)"""
    draw, flags = struct.unpack_from("<I", image, 32)[0], struct.unpack_from("<I", image, 44)[0]   # (hb_module_t)
    return bool(draw) and not flags & HB_F_DRAW_MIDI


def make_pack(name, data, version=1, out=None):
    """a data pack: an hb_file_t flagged HB_F_PACK, the data its image (code_size), nothing else"""
    if not 0 < len(name) <= 23 or not name.isascii():
        raise SystemExit(f"hbmod: pack name {name!r}: 1..23 ASCII characters")
    if not data:
        raise SystemExit("hbmod: an empty pack")
    h = {"magic": HB_MAGIC, "abi": HB_ABI, "flags": HB_F_PACK, "name": name, "version": int(version),
         "code_size": len(data), "data_size": 0, "bss_size": 0, "rt_size": 0, "worst_cycles": 0, "desc": 0,
         "base": BASE_A, "n_relocs": 0, "reserved": 0, "crc": 0}
    blob = pack(h, [], bytes(data))
    if len(blob) > PACK_MAX:
        raise SystemExit(f"hbmod: pack {name}: {len(blob)} B, a .dock is at most {PACK_MAX} B")
    path = Path(out) if out else OUTDIR / f"{name.lower()}.dock"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(blob)
    print(f"pack   {name:<10} {path}: {len(data)} B, crc {h['crc']:08x}")
    return path


def info(path):
    blob = Path(path).read_bytes()
    h, relocs, image = parse(blob)
    ok = crc_of(blob[:76], relocs, image) == h["crc"]
    print(f"{path}: {h['name']} v{h['version']} abi {h['abi']}, base {h['base']:#010x}, code {h['code_size']} B, "
          f"data {h['data_size']} B, bss {h['bss_size']} B, ram_text {h['rt_size']} B, {len(relocs)} relocs, "
          f"crc {h['crc']:08x} {'ok' if ok else 'BAD'}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dirs", nargs="*")
    ap.add_argument("--info", nargs="+")
    ap.add_argument("--pack", nargs=2, metavar=("NAME", "DATA"), help="a data pack named NAME from the file DATA")
    ap.add_argument("--version", default="1", help="the pack's version (--pack)")
    ap.add_argument("-o", dest="out", help="the pack's .dock (--pack; default build/modules/<name>.dock)")
    a = ap.parse_args()
    for p in a.info or []:
        info(p)
    if a.pack:
        make_pack(a.pack[0], Path(a.pack[1]).read_bytes(), a.version, a.out)
    for d in a.dirs:
        build_module(d)


if __name__ == "__main__":
    main()
