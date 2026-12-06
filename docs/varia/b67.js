// SPDX-License-Identifier: GPL-3.0-only
// Reads a .b67 tone library (a librarian's file of ZEN-Core tones as SysEx: each tone a run of Roland DT1 messages,
// one per block of the tone, 2700 bytes a tone) in the browser, and gives each tone's VA view (svz.js vaView).
// The blocks are placed by the "Z-Core Tone" address map of the FANTOM-06/07/08 MIDI Implementation (svz.js LAYOUT,
// its MIDI half): address bytes 3 and 4 name the block, whatever the instrument's base address (MC-101/707, FANTOM,
// JUPITER-X); 7-bit data, a multi-nibble field high nibble first, a value = the field - its bias.
import { LAYOUT, NAME_LEN, toneName, vaView } from "./svz.js";

export const SLOT = 2700;

/** a tone's DT1 messages -> { block address (bytes 3, 4 of the address, as 14 bits): data } */
export function dt1Blocks(d, from = 0, to = d.length) {
  const out = new Map();
  for (let i = from; i < to; i++) {
    if (d[i] !== 0xf0) continue;
    let j = i + 1;
    while (j < to && d[j] !== 0xf7) j++;
    if (j >= to) break;
    // F0 41 dev model[4] 12 address[4] data... sum F7
    if (d[i + 1] === 0x41 && d[i + 7] === 0x12 && j - i >= 14) out.set((d[i + 10] << 8) | d[i + 11], d.subarray(i + 12, j - 1));
    i = j;
  }
  return out;
}

function nibbles(data, off, n) {
  if (off + n > data.length) return null;
  if (n === 1) return data[off];
  let v = 0;
  for (let i = 0; i < n; i++) v = (v << 4) | (data[off + i] & 0x0f);
  return v;
}

// a value as the tone record holds it: bytes wide, signed or not (what a .svz of the same tone reads back)
function fit(v, bytes, signed) {
  const bits = 8 * bytes, m = 2 ** bits;
  v = ((v % m) + m) % m;
  return signed && v >= m / 2 ? v - m : v;
}

/** a tone's blocks -> a getter for svz.js vaView (a field that is not there reads 0) */
export function blockGetter(blocks) {
  return (fam, n, key, extra = 0) => {
    const L = LAYOUT[fam], f = L.f.find((x) => x[0] === key);
    const [, , bytes, signed, moff, nib, bias] = f;
    const [addr, base] = L.mi[n];
    const data = blocks.get(addr);
    if (moff === null || !data) return bytes === 16 ? new Uint8Array(16) : 0;
    const at = base + moff + (L.stride ? L.stride[1] * extra : 0);
    if (bytes === 16) {                         // 16 steps, each `nib` nibbles
      const out = new Uint8Array(16);
      for (let e = 0; e < 16; e++) out[e] = fit((nibbles(data, at + e * nib, nib) ?? bias) - bias, 1, true) & 255;
      return out;
    }
    const v = nibbles(data, at, nib);
    return v === null ? 0 : fit(v - bias, bytes, signed);
  };
}

/** a .b67's bytes -> { tones: [{ name, view, index }] } (every slot whose Tone Common block is there) */
export function readB67(bytes) {
  const d = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (d[0] !== 0xf0 || d[1] !== 0x41) throw new Error("not a .b67 tone library (it does not start with a Roland SysEx message)");
  const tones = [];
  const slots = d.length % SLOT === 0 ? d.length / SLOT : 0;
  const ranges = [];
  if (slots) for (let s = 0; s < slots; s++) ranges.push([s * SLOT, (s + 1) * SLOT]);
  else {                                        // (not whole slots: a tone starts at each Tone Common block)
    let start = 0;
    for (let i = 1; i < d.length; i++)
      if (d[i] === 0xf0 && d[i + 1] === 0x41 && d[i + 7] === 0x12 && d[i + 10] === 0 && d[i + 11] === 0) { ranges.push([start, i]); start = i; }
    ranges.push([start, d.length]);
  }
  ranges.forEach(([a, b], index) => {
    const blocks = dt1Blocks(d, a, b), cmn = blocks.get(0);
    if (!cmn || cmn.length < NAME_LEN) return;
    const name = toneName(cmn), get = blockGetter(blocks);
    tones.push({ index, name, view: vaView(name, get, { SW: get("MFX", 0, "SW"), TYPE: get("MFX", 0, "TYPE") }) });
  });
  return { tones };
}
