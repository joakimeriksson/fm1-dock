// SPDX-License-Identifier: GPL-3.0-only
// VAZ: VARIA's patches small, for its flash banks and the wire (modules/varia/tools/vapz.py, byte for byte): each
// patch is its name and the fields that differ from a neutral default patch, as (field gap, value - default) pairs
// in varints (zigzag for the value); a patch that would not be smaller goes raw.
//   record   kind u8 (0 sparse, 1 raw), name[16], then sparse: varint n, n x (varint gap, varint zigzag(delta));
//            raw: the VAP2 fields (int16 LE); then trailers: 'M' n, n x int8 the MFX fields (none: off), 'A' 8 bytes
//            (VARIA's arpeggiator, passed over)
//   pack     "VAZP", then records, each [varint length][record]   (what VARIA takes as a whole set)
import { COMMON, PARTIAL, MFX, MAGIC, SIZE, SIZE_V2 } from "./vapatch.js";

const NC = COMMON.length, NP = PARTIAL.length, NX = MFX.length;
export const NF = NC + 4 * NP;                    // a record's body (VAP2's fields); the MFX's: its 'M' trailer

// neutral values: a VA saw partial switched off, open filter, full levels (tools/vapz.py's DEFAULT)
const COMMON_D = { LEVEL: 127, BEND_UP: 2, BEND_DW: 2, UNISON_SIZE: 4, UNISON_DETN: 20, RING12: 127, RING34: 127,
  XMOD12_DEPTH: 1200, XMOD34_DEPTH: 1200, XMOD_OSC1: 127, XMOD_OSC3: 127, PHASE_LOCK: 1 };
const PART_D = { PW: 64, SSAW_DETUNE: 64, FAT: 64, OSC_ATT: 255, WAV_GAIN: 3, RX_BEND: 1, LEVEL: 127, RX_EXPR: 1, RX_HOLD: 1,
  FMODE: 1, SVF_TYPE: 1, CUTOFF: 1023, CUTOFF_KF_BP: 60, POLES: 4, ADSR: 1, AENV_T4: 300, AENV_L1: 1023,
  AENV_L2: 1023, AENV_L3: 1023, EQ_LO_FREQ: 200, EQ_MID_FREQ: 1000, EQ_MID_Q: 10, EQ_HI_FREQ: 2000,
  DLY_NOTE: 12, RANGE: 1, KRANGE_UP: 127, VRANGE_LO: 1, VRANGE_UP: 127, LFO1_FORM: 1, LFO1_RATE: 650,
  LFO1_NOTE: 12, LFO1_STEP_MAX: 15, LFO1_NSTEPS: 16, LFO2_FORM: 1, LFO2_RATE: 650, LFO2_NOTE: 12,
  LFO2_STEP_MAX: 15, LFO2_NSTEPS: 16 };
export const DEFAULT = [...COMMON.map((k) => COMMON_D[k] ?? 0), ...[0, 1, 2, 3].flatMap(() => PARTIAL.map((k) => PART_D[k] ?? 0))];

// VARIA's flash (modules/varia/varia_module.c): NBANK banks of HB_BANK_MAX bytes, each an 8-byte header and then
// [varint length][record]..., filled in order, a record never split; up to USER_MAX patches
export const USER_MAX = 64, NBANK = 9, BANK_DATA = 8176 - 8;

export function varint(n) {
  const out = [];
  for (;;) {
    const b = n & 0x7f;
    n = Math.floor(n / 128);
    out.push(b | (n ? 0x80 : 0));
    if (!n) return out;
  }
}
const zz = (v) => (v >= 0 ? v * 2 : -v * 2 - 1);

// a VAP3's (or VAP2's: MFX off) fields: the body's, then the MFX's
function fields(vap) {
  const m = String.fromCharCode(...vap.subarray(0, 4));
  if (!((m === MAGIC && vap.length === SIZE) || (m === "VAP2" && vap.length === SIZE_V2))) throw new Error("not a VAP3 / VAP2 patch");
  const dv = new DataView(vap.buffer, vap.byteOffset, vap.byteLength), vals = new Array(NF), x = new Array(NX).fill(0);
  for (let i = 0; i < NF; i++) vals[i] = dv.getInt16(20 + 2 * i, true);
  if (m === MAGIC) for (let i = 0; i < NX; i++) x[i] = dv.getInt16(20 + 2 * (NF + i), true);
  return { vals, x };
}

/** one VAP3 (or VAP2) -> its VAZ record (Uint8Array) */
export function record(vap) {
  const { vals, x } = fields(vap), name = vap.subarray(4, 20);
  const trailer = x[0] ? [0x4d, NX, ...x.map((v) => v & 255)] : [];
  const body = [];
  let n = 0, last = -1;
  for (let i = 0; i < NF; i++) if (vals[i] !== DEFAULT[i]) n++;
  body.push(...varint(n));
  for (let i = 0; i < NF; i++) {
    if (vals[i] === DEFAULT[i]) continue;
    body.push(...varint(i - last), ...varint(zz(vals[i] - DEFAULT[i])));
    last = i;
  }
  if (body.length < 2 * NF) return Uint8Array.from([0, ...name, ...body, ...trailer]);
  return Uint8Array.from([1, ...name, ...vap.subarray(20, 20 + 2 * NF), ...trailer]);
}

// the MFX fields from a record's trailers, from p ('M': them; 'A': passed over; none: off)
function trailers(rec, p, dv) {
  while (p < rec.length) {
    if (rec[p] === 0x41 && p + 9 <= rec.length) p += 9;
    else if (rec[p] === 0x4d && p + 2 + rec[p + 1] <= rec.length) {
      for (let i = 0; i < Math.min(rec[p + 1], NX); i++) dv.setInt16(20 + 2 * (NF + i), (rec[p + 2 + i] << 24) >> 24, true);
      p += 2 + rec[p + 1];
    } else break;
  }
}

/** a record -> VAP3 bytes (what VARIA's decoder gives) */
export function decode(rec) {
  const out = new Uint8Array(SIZE), dv = new DataView(out.buffer);
  for (let i = 0; i < 4; i++) out[i] = MAGIC.charCodeAt(i);
  out.set(rec.subarray(1, 17), 4);
  if (rec[0] === 1) { out.set(rec.subarray(17, 17 + 2 * NF), 20); trailers(rec, 17 + 2 * NF, dv); return out; }
  const vals = DEFAULT.slice();
  let p = 17;
  const rd = () => { let n = 0, s = 1; for (;;) { const b = rec[p++]; n += (b & 0x7f) * s; s *= 128; if (!(b & 0x80)) return n; } };
  const n = rd();
  let at = -1;
  for (let k = 0; k < n; k++) { at += rd(); const z = rd(); vals[at] = DEFAULT[at] + (z & 1 ? -(z + 1) / 2 : z / 2); }
  vals.forEach((x, i) => dv.setInt16(20 + 2 * i, x, true));
  trailers(rec, p, dv);
  return out;
}

/** VAP3 (or VAP2) patches -> a VAZP pack (Uint8Array) */
export function pack(vaps) {
  const out = [0x56, 0x41, 0x5a, 0x50];          // "VAZP"
  for (const v of vaps) { const r = record(v); out.push(...varint(r.length), ...r); }
  return Uint8Array.from(out);
}

/** a VAZP pack -> its VAP3 patches */
export function unpack(bytes) {
  if (String.fromCharCode(...bytes.subarray(0, 4)) !== "VAZP") throw new Error("not a VAZP pack");
  const out = [];
  let p = 4;
  while (p < bytes.length) {
    let n = 0, s = 1;
    for (;;) { const b = bytes[p++]; n += (b & 0x7f) * s; s *= 128; if (!(b & 0x80)) break; }
    out.push(decode(bytes.subarray(p, p + n)));
    p += n;
  }
  return out;
}

/** the banks VARIA fills with these records (their lengths): bytes used per bank, and whether it all fits */
export function bankFit(recLengths) {
  const banks = [];
  let used = 0, fits = recLengths.length <= USER_MAX, at = -1;
  recLengths.forEach((n, i) => {
    const need = varint(n).length + n;
    if (used + need > BANK_DATA && used) { banks.push(used); used = 0; }
    if (banks.length >= NBANK && fits) { fits = false; at = i; }
    used += need;
  });
  if (used) banks.push(used);
  return { banks, fits, firstOut: at, capacity: NBANK * BANK_DATA, used: banks.reduce((a, b) => a + b, 0) };
}
