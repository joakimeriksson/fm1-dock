// SPDX-License-Identifier: GPL-3.0-only
// docs/varia's import on node, with no tone file of anyone's: the public set through vapz.js (unpacked and packed
// again, byte for byte, and as modules/varia/tools/vapz.py packs it), every patch of it sounding in varia.wasm, and a
// tone made here from svz.js's LAYOUT both as a .svz record and as .b67 SysEx (the two readers must agree).
//   node tests/varia_import_test.mjs
import { readFileSync, writeFileSync, mkdtempSync, rmSync } from "node:fs";
import { execFileSync } from "node:child_process";
import { tmpdir } from "node:os";
import { join } from "node:path";
import * as Z from "../docs/varia/vapz.js";
import { pack, SIZE, MFX, MFX_TYPES } from "../docs/varia/vapatch.js";
import { LAYOUT, readSvz } from "../docs/varia/svz.js";
import { readB67, SLOT } from "../docs/varia/b67.js";

const ROOT = new URL("..", import.meta.url).pathname;
let failed = 0;
const ok = (c, what) => { console.log(`${c ? "ok  " : "FAIL"} ${what}`); if (!c) failed++; };
const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

// ------------------------------------------------------------------ the public set ---
const vaz = new Uint8Array(readFileSync(join(ROOT, "modules/varia/sets/varia-public-64.vaz")));
const vaps = Z.unpack(vaz);
ok(vaps.length === 64 && vaps.every((v) => v.length === SIZE), `the public set: ${vaps.length} VAP3 patches`);
const mfxOf = (v) => new DataView(v.buffer, v.byteOffset).getInt16(SIZE - 2 * MFX.length, true);
ok(vaps.every((v, i) => (i < 56) === !mfxOf(v)), "1..56 have no MFX, 57..64 one each");
const py = JSON.parse(execFileSync("python3", [join(ROOT, "modules/varia/tools/vapatch.py"), "mfx-json"]).toString());
ok(JSON.stringify(py.fields) === JSON.stringify(MFX) && JSON.stringify(py.types) === JSON.stringify(MFX_TYPES),
  "vapatch.js's MFX types equal tools/vapatch.py's");
ok(same(Z.pack(vaps), vaz), "vapz.js packs them again byte for byte");
const dir = mkdtempSync(join(tmpdir(), "varia-import-"));
try {
  const files = vaps.map((v, i) => { const f = join(dir, `${String(i).padStart(2, "0")}.vap`); writeFileSync(f, v); return f; });
  execFileSync("python3", [join(ROOT, "modules/varia/tools/vapz.py"), "pack", join(dir, "py.vaz"), ...files]);
  ok(same(new Uint8Array(readFileSync(join(dir, "py.vaz"))), Z.pack(vaps)), "vapz.js's pack equals tools/vapz.py's");
} finally { rmSync(dir, { recursive: true, force: true }); }
const fit = Z.bankFit(vaps.map((v) => Z.record(v).length));
ok(fit.fits && fit.banks.length <= Z.NBANK, `the bank fit: ${fit.banks.length} banks, ${fit.used} B`);

// ------------------------------------------------------------------ the engine ---
const { instance } = await WebAssembly.instantiate(readFileSync(join(ROOT, "docs/varia/varia.wasm")), {});
const x = instance.exports;
x.va_w_setup(16, 7);
function render(vap, note = 60) {
  new Uint8Array(x.memory.buffer).set(vap, x.va_w_patch());
  if (x.va_w_load() < 0) return NaN;
  x.va_w_note_on(note, 100);
  let peak = 0;
  for (let b = 0; b < 240; b++) {
    if (b === 180) x.va_w_note_off(note);
    x.va_w_render(128);
    for (const s of new Float32Array(x.memory.buffer, x.va_w_out(0), 128)) peak = Number.isFinite(s) ? Math.max(peak, Math.abs(s)) : NaN;
  }
  x.va_w_panic();
  return peak;
}
const peaks = vaps.map((v) => render(v));
ok(peaks.every((p) => p > 1e-3 && p < 8), `varia.wasm plays all ${vaps.length} (peaks ${Math.min(...peaks).toFixed(3)} .. ${Math.max(...peaks).toFixed(3)})`);

// ------------------------------------------------------------------ the MFX ---
// each type on the set's first patch: its record keeps it (an 'M' trailer), the wasm plays it, and it changes the sound
{
  const base = vaps[0], dry = [];
  const tone = (vap) => {
    new Uint8Array(x.memory.buffer).set(vap, x.va_w_patch());
    x.va_w_load(); x.va_w_note_on(48, 100);
    const out = [];
    for (let b = 0; b < 200; b++) { x.va_w_render(128); out.push(...new Float32Array(x.memory.buffer, x.va_w_out(0), 128)); }
    x.va_w_panic();
    return out;
  };
  const d0 = tone(base);
  let good = 0;
  MFX_TYPES.forEach(([name, ps], t) => {
    if (!t) return;
    const v = base.slice(), dv = new DataView(v.buffer);
    const at = SIZE - 2 * MFX.length;
    dv.setInt16(at, t, true);
    ps.forEach((q, i) => dv.setInt16(at + 2 * (1 + i), q[3], true));
    const r = Z.record(v), back = Z.decode(r);
    const o = tone(v);
    const diff = o.reduce((a, s, i) => a + (s - d0[i]) ** 2, 0) / d0.reduce((a, s) => a + s * s, 0);
    if (same(back, v) && r[r.length - 10] === 0x4d && o.every(Number.isFinite) && diff > 1e-3) good++;
    else console.log(`  ${name}: diff ${diff}`);
  });
  ok(good === MFX_TYPES.length - 1, `every MFX type kept by its record and heard in varia.wasm (${good} of ${MFX_TYPES.length - 1})`);
}

// ------------------------------------------------------------------ the two readers ---
// a tone of our own: a saw on partial 1 through the ladder filter, the other partials off
const vals = {
  CMN: { LEVEL: 110, BEND_RANGE_UP: 2, BEND_RANGE_DW: 2, MONO_POLY: 1 },
  MFX: {}, SCMN: { UNISON_SIZE: 4, UNISON_DETN: 20 }, SPMT: { PTL_PHS_LOCK: 1, XMOD12_DEPTH: 1200, XMOD34_DEPTH: 1200 },
  PMT: { PTL_SW: [1, 0, 0, 0], KRANGE_UP: 127, VRANGE_LO: 1, VRANGE_UP: 127 },
  PTL: { LEVEL: 127, CUTOFF: 600, RESO: 300, FILTER_TYPE: 1, WAV_GAIN: 3, RX_BEND: 1, CUTOFF_KF: 50, PIT_CRS: -12, PAN: -10 },
  SPTL: { OSC_TYPE: 1, VA_FORM: 0, PW: 64, FAT: 64, OSC_ATT: 255, FILTER_MODE: 1, FILTER_SLOPE: 2, SSAW_DETUNE: 64 },
  PENV: { L0: -20 }, FENV: { DEPTH: 30, T1: 10, T2: 400, L1: 1023, L2: 300 }, AENV: { T1: 5, T2: 300, T4: 200, L1: 1023, L2: 800, L3: 800 },
  LFO: { form: 1, rate: 500, pit_depth: 3, step: 0 }, MCTL: { SRC: 0 }, EQ: { LO_FREQ: 200, MID_FREQ: 1000, HI_FREQ: 2000, MID_Q: 10 },
};
const pick = (fam, key, n) => { const v = vals[fam][key]; return Array.isArray(v) ? v[n] : v ?? 0; };
const rec = new Uint8Array(1632), dv = new DataView(rec.buffer);
const name = "Import Test Saw ";
for (let i = 0; i < 16; i++) rec[i] = name.charCodeAt(i);
const blocks = new Map();                       // block address -> bytes
for (const [fam, L] of Object.entries(LAYOUT)) {
  L.svz.forEach((base, n) => {
    for (let e = 0; e < (L.stride ? (fam === "LFO" ? 2 : 4) : 1); e++) {
      for (const [key, off, bytes, signed, moff, nib, bias] of L.f) {
        const v = pick(fam, key, n), at = base + off + (L.stride ? L.stride[0] * e : 0);
        if (bytes === 16) for (let k = 0; k < 16; k++) rec[at + k] = (v + k - 8) & 255;
        else if (bytes === 2) signed ? dv.setInt16(at, v, true) : dv.setUint16(at, v, true);
        else signed ? dv.setInt8(at, v) : dv.setUint8(at, v);
        if (moff === null) continue;
        const [addr, mb] = L.mi[n], blk = blocks.get(addr) || [];
        blocks.set(addr, blk);
        const put = (o, raw) => { for (let q = blk.length; q < o + nib; q++) blk[q] = 0; if (nib === 1) blk[o] = raw; else for (let q = 0; q < nib; q++) blk[o + q] = (raw >> (4 * (nib - 1 - q))) & 15; };
        const mo = mb + moff + (L.stride ? L.stride[1] * e : 0);
        if (bytes === 16) for (let k = 0; k < 16; k++) put(mo + k * nib, v + k - 8 + bias);
        else put(mo, v + bias);
      }
    }
  });
}
for (let i = 0; i < 16; i++) blocks.get(0)[i] = name.charCodeAt(i);
// a .svz: header, a directory of one PAT chunk, the chunk (CRCs are not checked by the reader)
const chunk = new Uint8Array(16 + 4 + rec.length), cv = new DataView(chunk.buffer);
cv.setUint32(0, 1, true); cv.setUint32(4, rec.length, true); cv.setUint32(8, 20, true);
chunk.set(rec, 20);
const svz = new Uint8Array(32 + chunk.length), sv = new DataView(svz.buffer);
svz.set([..."SVZa"].map((c) => c.charCodeAt(0)));
svz.set([..."PATaZCOR"].map((c) => c.charCodeAt(0)), 16);
sv.setUint32(24, 32, true); sv.setUint32(28, chunk.length, true);
svz.set(chunk, 32);
// a .b67 tone: one DT1 message a block (F0 41 10 00 00 00 5B 12 addr[4] data sum F7), padded to a whole slot
const slot = [];
for (const [addr, data] of [...blocks].sort((p, q) => p[0] - q[0])) slot.push(0xf0, 0x41, 0x10, 0, 0, 0, 0x5b, 0x12, 0x02, 0x10, addr >> 8, addr & 255, ...data, 0, 0xf7);
ok(slot.length <= SLOT, `the SysEx tone fits a .b67 slot (${slot.length} of ${SLOT} B)`);
const b67 = new Uint8Array(SLOT);
b67.set(slot.slice(0, SLOT));
const a = readSvz(svz).tones[0], b = readB67(b67).tones[0];
ok(a && b && a.name === "Import Test Saw" && b.name === a.name, "both readers find the tone and its name");
const pa = pack(a.view), pb = pack(b.view);
ok(a.view.playable && same(pa.bytes, pb.bytes), "the .svz and the .b67 of the same tone give the same VARIA patch");
ok(render(pa.bytes, 48) > 1e-3, "and it sounds");

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
