// SPDX-License-Identifier: GPL-3.0-only
// VARIA's patch (VAP3) from a tone's virtual-analog view (svz.js vaView: the oscillators, filters, envelopes, LFOs,
// matrix and structure of a four-partial tone, as raw values and labels). The layout and the neutral names are
// modules/varia/tools/vapatch.py's; the values are copied as they are (raw parameter values, enums as the codes of
// the public lists): no sound law is applied here, the engine interprets them.
//   import { pack } from "./vapatch.js";   const { bytes, dropped } = pack(view);

export const VA_FORMS = ["SAW", "SQR", "TRI", "SIN", "RAMP", "SAWPLS", "TRI2", "TRI3", "SIN2"];
export const SVF_TYPES = ["OFF", "LPF", "BPF", "HPF", "PKG", "LPF2", "LPF3"];
export const VCF_TYPES = ["VCF1", "JP", "MG", "P5"];
export const DELAY_MODES = ["NORMAL", "HOLD", "KEYOFF-NORMAL", "KEYOFF-DECAY"];
export const NOTES = ["1/64T", "1/64", "1/32T", "1/32", "1/16T", "1/32.", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.",
  "1/4", "1/2T", "1/4.", "1/2", "1T", "1/2.", "1", "2T", "1.", "2", "4"];
export const LFO_FORMS = ["SIN", "TRI", "SAW-UP", "SAW-DW", "SQR", "RND", "TRP", "S&H", "CHS", "VSIN", "STEP"];
export const FADE_MODES = ["ON-IN", "ON-OUT", "OFF-IN", "OFF-OUT"];
export const PAIRS = ["OFF", "SYNC", "RING", "XMOD", "XMOD2"];
// matrix destinations, in the engine's order; code = index + 1, 0 = none
export const MX_DSTS = ["PW", "PWM", "PCH", "CUT", "RES", "LEV", "PAN", "ATT", "PIT-LFO1", "PIT-LFO2", "FLT-LFO1",
  "FLT-LFO2", "AMP-LFO1", "AMP-LFO2", "LFO1-RATE", "LFO2-RATE", "SSAW-DETN", "FAT"];
// destinations the engine does not model, kept as MX_X0 + index (shown by the editor, skipped by the engine)
export const MX_X0 = 32;
export const MX_XDSTS = ["PAN-LFO1", "PAN-LFO2", "PIT-ATK", "PIT-DCY", "PIT-REL", "FLT-ATK", "FLT-DCY", "FLT-REL", "AMP-ATK",
  "AMP-DCY", "AMP-REL", "XMOD", "XMOD-OSC1-LEV", "XMOD-OSC2-LEV", "XMOD-OSC3-LEV", "XMOD-OSC4-LEV",
  "RING", "DRY", "CHO", "REV", "FX-CTRL1", "FX-CTRL2", "FX-CTRL3", "FX-CTRL4", "PMT", "FXM",
  "PAN-LFO", "LFO1-DLY", "LFO2-DLY"];
// matrix sources: 1.. as below, CCnn = 100 + nn
export const SRC = { VELOCITY: 1, KEYFOLLOW: 2, LFO1: 3, LFO2: 4, "PIT-ENV": 5, "FLT-ENV": 6, "AMP-ENV": 7, BEND: 8, AFT: 9 };

// the file format's labels -> VARIA's neutral names (the codes are the same: the position in the lists above)
export const ALIAS = { JUNO: "SAWPLS",
  "TVF-LFO1": "FLT-LFO1", "TVF-LFO2": "FLT-LFO2", "TVA-LFO1": "AMP-LFO1", "TVA-LFO2": "AMP-LFO2",
  "TVF-ATK": "FLT-ATK", "TVF-DCY": "FLT-DCY", "TVF-REL": "FLT-REL", "TVA-ATK": "AMP-ATK", "TVA-DCY": "AMP-DCY",
  "TVA-REL": "AMP-REL", "MFX-CTRL1": "FX-CTRL1", "MFX-CTRL2": "FX-CTRL2", "MFX-CTRL3": "FX-CTRL3",
  "MFX-CTRL4": "FX-CTRL4", "TVF-ENV": "FLT-ENV", "TVA-ENV": "AMP-ENV" };
const SLOPES = { "-12": 2, "-18": 3, "-24 [dB/Oct]": 4 };
// the four system controls as the sources VARIA has (the mod wheel, aftertouch, CC 2, CC 4); TEMPO is dropped
const SYS_CTRL = { "SYS-CTRL1": "CC01", "SYS-CTRL2": "AFT", "SYS-CTRL3": "CC02", "SYS-CTRL4": "CC04" };

export const COMMON = ["LEVEL", "OCTAVE", "PIT_CRS", "PIT_FINE", "BEND_UP", "BEND_DW", "ANALOG_FEEL",
  "UNISON_SW", "UNISON_SIZE", "UNISON_DETN", "RND_PIT_VAL", "BEND_FINE_UP", "BEND_FINE_DW",
  "PAIR12", "PAIR34", "RING12", "RING34", "RING_OSC1", "RING_OSC2", "RING_OSC3", "RING_OSC4",
  "XMOD12_DEPTH", "XMOD34_DEPTH", "XMOD_OSC1", "XMOD_OSC2", "XMOD_OSC3", "XMOD_OSC4",
  "XMOD2_12", "XMOD2_34", "PHASE_LOCK", "MONO", "LEGATO", "PORTA_SW", "PORTA_TIME"];
const ENV9 = ["DEPTH", "T1", "T2", "T3", "T4", "L0", "L1", "L2", "L3", "L4"];
const LFOF = ["FORM", "RATE", "SYNC", "NOTE", "DELAY", "FADE", "FADE_MODE", "KEY_TRIG", "OFST", "PIT", "FLT", "AMP",
  "PAN", "PHASE_POS", "DETN", "NSTEPS", "STEP_MAX", ...Array.from({ length: 16 }, (_, i) => `STEP${i}`)];
export const PARTIAL = ["INCL", "OSC_KIND", "VA_FORM", "PW", "PWM_DEPTH", "SSAW_DETUNE", "FAT", "OSC_ATT", "WAV_GAIN",
  "PIT_CRS", "PIT_FINE", "PIT_RND", "RX_BEND", "LEVEL", "PAN", "PAN_RND", "LEVEL_VSENS", "RX_EXPR", "RX_HOLD",
  "FMODE", "SVF_TYPE", "CUTOFF", "RESO", "CUTOFF_KF", "CUTOFF_VSENS", "CUTOFF_KF_BP", "POLES", "VCF_TYPE",
  "HPF_CUTOFF", "VCF_GC", "ADSR", ...ENV9.map((k) => `PENV_${k}`), ...ENV9.map((k) => `FENV_${k}`),
  "AENV_T1", "AENV_T2", "AENV_T3", "AENV_T4", "AENV_L1", "AENV_L2", "AENV_L3",
  "EQ_SW", "EQ_LO_GAIN", "EQ_LO_FREQ", "EQ_MID_GAIN", "EQ_MID_FREQ", "EQ_MID_Q", "EQ_HI_GAIN", "EQ_HI_FREQ",
  "DLY_MODE", "DLY_SYNC", "DLY_NOTE", "DLY_TIME",
  "RANGE", "KRANGE_LO", "KRANGE_UP", "KFADE_LO", "KFADE_UP", "VRANGE_LO", "VRANGE_UP", "VFADE_LO", "VFADE_UP",
  ...LFOF.map((k) => `LFO1_${k}`), ...LFOF.map((k) => `LFO2_${k}`),
  ...[1, 2, 3, 4].flatMap((c) => ["SRC", "DST1", "DST2", "DST3", "DST4", "SENS1", "SENS2", "SENS3", "SENS4"].map((k) => `MX${c}_${k}`))];
// VARIA's MFX (tools/vapatch.py MFX, MFX_TYPES: the same, tests/varia_import_test.mjs checks): one effect a patch,
// its type and up to six parameters [name, low, high, default, unit]. An imported tone's effect is left out (MFX off):
// the tone files' effect numbers are not mapped (no public list of them to map from).
export const MFX = ["MFX_TYPE", "MFX_P1", "MFX_P2", "MFX_P3", "MFX_P4", "MFX_P5", "MFX_P6", "MFX_RSV"];
export const MFX_TYPES = [
  ["THRU", []],
  ["DRIVE", [["DRIVE", 0, 127, 64, "INT"], ["TONE", 0, 127, 80, "INT"], ["LEVEL", 0, 127, 90, "INT"], ["CURVE", 0, 2, 0, "CURVE"], ["MIX", 0, 127, 127, "PCT"]]],
  ["PHASER", [["RATE", 0, 127, 40, "RATE"], ["DEPTH", 0, 127, 90, "INT"], ["RESO", 0, 127, 60, "INT"], ["SYNC", 0, 23, 0, "SYNC"], ["MANUAL", 0, 127, 64, "PHZ"], ["MIX", 0, 127, 64, "PCT"]]],
  ["CHORUS", [["RATE", 0, 127, 50, "RATE"], ["DEPTH", 0, 127, 60, "INT"], ["MIX", 0, 127, 64, "PCT"], ["SYNC", 0, 23, 0, "SYNC"], ["DELAY", 0, 127, 40, "CMS"], ["WIDTH", 0, 127, 127, "INT"]]],
  ["ENSEMBLE", [["RATE", 0, 127, 53, "RATE"], ["DEPTH", 0, 127, 70, "INT"], ["MIX", 0, 127, 80, "PCT"], ["SHIMMR", 0, 127, 50, "INT"], ["SPREAD", 0, 127, 100, "INT"]]],
  ["FLANGER", [["RATE", 0, 127, 24, "RATE"], ["DEPTH", 0, 127, 80, "INT"], ["FEEDBK", -63, 63, 40, "SIGN"], ["SYNC", 0, 23, 0, "SYNC"], ["MANUAL", 0, 127, 30, "FMS"], ["MIX", 0, 127, 64, "PCT"]]],
  ["TREMOLO", [["RATE", 0, 127, 96, "RATE"], ["DEPTH", 0, 127, 80, "INT"], ["SHAPE", 0, 3, 0, "SHAPE"], ["SYNC", 0, 23, 0, "SYNC"]]],
  ["AUTOPAN", [["RATE", 0, 127, 64, "RATE"], ["DEPTH", 0, 127, 100, "INT"], ["SHAPE", 0, 3, 0, "SHAPE"], ["SYNC", 0, 23, 0, "SYNC"]]],
  ["CRUSH", [["BITS", 3, 16, 8, "BITS"], ["DOWN", 1, 48, 4, "SRATE"], ["MIX", 0, 127, 127, "PCT"], ["TONE", 0, 127, 127, "INT"]]],
  ["RINGMOD", [["FREQ", 0, 127, 64, "RFREQ"], ["MIX", 0, 127, 100, "PCT"], ["TRACK", 0, 1, 0, "ONOFF"]]]];
export const MAGIC = "VAP3";                      // "VAP2": the same without the MFX fields (MFX off)
export const SIZE = 4 + 16 + 2 * (COMMON.length + 4 * PARTIAL.length + MFX.length);
export const SIZE_V2 = SIZE - 2 * MFX.length;

const raw = (f, d = 0) => (f === undefined || f === null ? d : typeof f === "object" ? f.value : f);
const label = (f) => (f && typeof f === "object" ? f.label ?? null : null);
const nl = (lab) => ALIAS[lab] ?? lab;
const code = (table, f, d) => { const i = table.indexOf(nl(label(f))); return i >= 0 ? i : d; };
const b = (x) => (x ? 1 : 0);
const int = (x) => Math.trunc(Number(x));

// in a structured pair (sync, ring, cross-mod) the modulator follows the carrier's switch
function sounding(view, p) {
  const pair = view.structure[p.index <= 2 ? "pair12" : "pair34"];
  if ((label(pair) || "OFF") !== "OFF" && (p.index === 2 || p.index === 4)) return !!view.partials[p.index - 2].on;
  return !!p.on;
}

function partialValues(view, p, dropped) {
  const o = p.osc, pi = p.pitch, a = p.amp, fl = p.filter, kind = label(o.OSC_TYPE);
  const v = { INCL: b(sounding(view, p) && !!p.synthesised), OSC_KIND: kind === "Noise" ? 2 : kind === "SuperSAW" ? 1 : 0,
    VA_FORM: code(VA_FORMS, o.VA_FORM, 0), PW: raw(o.PW, 64), PWM_DEPTH: raw(o.PWM_DEPTH, 0),
    SSAW_DETUNE: raw(o.SSAW_DETUNE, 64), FAT: raw(o.FAT, 64), OSC_ATT: raw(o.OSC_ATT, 255), WAV_GAIN: raw(o.WAV_GAIN, 2),
    PIT_CRS: raw(pi.PIT_CRS, 0), PIT_FINE: raw(pi.PIT_FINE, 0), PIT_RND: raw(pi.PIT_RND, 0), RX_BEND: b(raw(pi.RX_BEND, 1)),
    LEVEL: raw(a.LEVEL, 127), PAN: raw(a.PAN, 0), PAN_RND: raw(a.PAN_RND, 0), LEVEL_VSENS: raw(a.LEVEL_VSENS, 0),
    RX_EXPR: b(raw(a.RX_EXPR, 1)), RX_HOLD: b(raw(a.RX_HOLD, 1)),
    FMODE: label(fl.FILTER_MODE) === "VCF" ? 1 : 0, SVF_TYPE: code(SVF_TYPES, fl.FILTER_TYPE, 1),
    CUTOFF: raw(fl.CUTOFF, 1023), RESO: raw(fl.RESO, 0), CUTOFF_KF: raw(fl.CUTOFF_KF, 0),
    CUTOFF_VSENS: raw(fl.CUTOFF_VSENS, 0), CUTOFF_KF_BP: raw(fl.CUTOFF_KF_BP, 60),
    POLES: SLOPES[label(fl.FILTER_SLOPE)] ?? 4, VCF_TYPE: code(VCF_TYPES, fl.VCF_TYPE, 0),
    HPF_CUTOFF: raw(fl.HPF_CUTOFF, 0), VCF_GC: raw(fl.VCF_GC, 0), ADSR: b(raw(fl.ADSR_ENV_SW, 0)) };
  const vf = label(o.VA_FORM);
  if (vf !== null && !VA_FORMS.includes(nl(vf)) && kind === "VA") dropped.push(`VA_FORM ${vf}`);
  for (const env of ["PENV", "FENV"]) {
    const e = p[env.toLowerCase()];
    for (const k of ENV9) v[`${env}_${k}`] = raw(e[k], 0);
  }
  for (const k of ["T1", "T2", "T3", "T4"]) v[`AENV_${k}`] = raw(p.aenv[k], 0);
  for (const k of ["L1", "L2", "L3"]) v[`AENV_${k}`] = raw(p.aenv[k], 1023);
  const eq = p.eq || {};
  Object.assign(v, { EQ_SW: b(raw(eq.SW, 0)), EQ_LO_GAIN: raw(eq.LO_GAIN, 0), EQ_LO_FREQ: raw(eq.LO_FREQ, 200),
    EQ_MID_GAIN: raw(eq.MID_GAIN, 0), EQ_MID_FREQ: raw(eq.MID_FREQ, 1000), EQ_MID_Q: raw(eq.MID_Q, 10),
    EQ_HI_GAIN: raw(eq.HI_GAIN, 0), EQ_HI_FREQ: raw(eq.HI_FREQ, 2000) });
  const dl = p.delay || {};
  Object.assign(v, { DLY_MODE: code(DELAY_MODES, dl.DELAY_MODE, 0), DLY_SYNC: b(raw(dl.DLY_TIME_SYNC, 0)),
    DLY_NOTE: code(NOTES, dl.DLY_TIME_NOTE, 12), DLY_TIME: raw(dl.DLY_TIME, 0) });
  const r = p.range || {};
  v.RANGE = "KRANGE_LO" in r ? 1 : 0;
  for (const k of ["KRANGE_LO", "KRANGE_UP", "KFADE_LO", "KFADE_UP", "VRANGE_LO", "VRANGE_UP", "VFADE_LO", "VFADE_UP"]) v[k] = int(r[k] || 0);
  for (const n of [1, 2]) {
    const lf = p[`lfo${n}`] || {};
    const hexs = typeof lf.step === "string" ? lf.step : "";
    const steps = [];
    for (let i = 0; i + 1 < hexs.length; i += 2) steps.push(parseInt(hexs.slice(i, i + 2), 16));
    steps.length = Math.min(steps.length, 16);
    const form = label(lf.form);
    Object.assign(v, { [`LFO${n}_FORM`]: LFO_FORMS.includes(form) ? LFO_FORMS.indexOf(form) : form === null ? 1 : 0,
      [`LFO${n}_RATE`]: raw(lf.rate, 650), [`LFO${n}_SYNC`]: label(lf.rate_sync) === "ON" ? 1 : 0,
      [`LFO${n}_NOTE`]: code(NOTES, lf.rate_note, -1), [`LFO${n}_DELAY`]: raw(lf.delay, 0), [`LFO${n}_FADE`]: raw(lf.fade, 0),
      [`LFO${n}_FADE_MODE`]: code(FADE_MODES, lf.fade_mode, 0), [`LFO${n}_KEY_TRIG`]: b(raw(lf.key_trig, 0)),
      [`LFO${n}_OFST`]: raw(lf.ofst, 0), [`LFO${n}_PIT`]: raw(lf.pit_depth, 0), [`LFO${n}_FLT`]: raw(lf.tvf_depth, 0),
      [`LFO${n}_AMP`]: raw(lf.tva_depth, 0), [`LFO${n}_PAN`]: raw(lf.pan_depth, 0), [`LFO${n}_PHASE_POS`]: raw(lf.phase_pos, 0),
      [`LFO${n}_DETN`]: raw(lf.rate_detn, 0), [`LFO${n}_NSTEPS`]: steps.length, [`LFO${n}_STEP_MAX`]: raw(lf.step_max, 15) });
    for (let i = 0; i < 16; i++) { const x = i < steps.length ? steps[i] : 0; v[`LFO${n}_STEP${i}`] = x > 127 ? x - 256 : x; }
  }
  const mats = p.matrix || [];
  for (let c = 1; c <= 4; c++) {
    const m = c <= mats.length ? mats[c - 1] : { src: null, dst: [] };
    let s = label(m.src) || "OFF";
    s = SYS_CTRL[s] ?? s;
    const ns = nl(s);
    const sc = ns in SRC ? SRC[ns] : s.startsWith("CC") && /^\d+$/.test(s.slice(2)) ? 100 + int(s.slice(2)) : 0;
    v[`MX${c}_SRC`] = sc;
    for (let k = 1; k <= 4; k++) {
      const d = k <= m.dst.length ? m.dst[k - 1] : { dst: null, sens: 0 };
      const dl_ = label(d.dst) || "OFF", sens = int(d.sens || 0), nd = nl(dl_);
      const dc = MX_DSTS.includes(nd) ? MX_DSTS.indexOf(nd) + 1 : MX_XDSTS.includes(nd) ? MX_X0 + MX_XDSTS.indexOf(nd) : 0;
      if (s !== "OFF" && dl_ !== "OFF" && sens && (!dc || dc >= MX_X0)) dropped.push(`${s}->${dl_}` + (dc ? " (kept)" : ""));
      v[`MX${c}_DST${k}`] = sc ? dc : 0;
      v[`MX${c}_SENS${k}`] = sc && dc ? sens : 0;
    }
  }
  return PARTIAL.map((k) => int(v[k]));
}

function commonValues(view) {
  const c = view.common, vo = view.voice || {}, st = view.structure;
  const v = { LEVEL: raw(c.LEVEL, 127), OCTAVE: raw(c.OCTAVE, 0), PIT_CRS: raw(c.PIT_CRS, 0), PIT_FINE: raw(c.PIT_FINE, 0),
    BEND_UP: raw(c.BEND_RANGE_UP, 2), BEND_DW: raw(c.BEND_RANGE_DW, 2), ANALOG_FEEL: raw(c.ANALOG_FEEL, 0),
    UNISON_SW: b(raw(vo.UNISON_SW, 0)), UNISON_SIZE: raw(vo.UNISON_SIZE, 4), UNISON_DETN: raw(vo.UNISON_DETN, 20),
    RND_PIT_VAL: raw(vo.RND_PIT_VAL, 0), BEND_FINE_UP: raw(vo.BEND_RANGE_FINE_UP, 0), BEND_FINE_DW: raw(vo.BEND_RANGE_FINE_DW, 0),
    PAIR12: code(PAIRS, st.pair12, 0), PAIR34: code(PAIRS, st.pair34, 0), RING12: raw(st.RING12_LEVEL, 127),
    RING34: raw(st.RING34_LEVEL, 127), XMOD12_DEPTH: raw(st.XMOD12_DEPTH, 1200), XMOD34_DEPTH: raw(st.XMOD34_DEPTH, 1200),
    XMOD_OSC1: raw(st.XMOD_OSC1_LEVEL, 127), XMOD_OSC2: raw(st.XMOD_OSC2_LEVEL, 0), XMOD_OSC3: raw(st.XMOD_OSC3_LEVEL, 127),
    XMOD_OSC4: raw(st.XMOD_OSC4_LEVEL, 0), XMOD2_12: raw(st.XMOD2_12_DEPTH, 0), XMOD2_34: raw(st.XMOD2_34_DEPTH, 0),
    PHASE_LOCK: (label(st.PTL_PHS_LOCK) || "ON") === "ON" ? 1 : 0, MONO: label(c.MONO_POLY) === "MONO" ? 1 : 0,
    LEGATO: b(raw(c.LEGATO_SW, 0)), PORTA_SW: b(raw(c.PORTA_SW, 0)), PORTA_TIME: raw(c.PORTA_TIME, 0) };
  for (let i = 1; i <= 4; i++) v[`RING_OSC${i}`] = raw(st[`RING_OSC${i}_LEVEL`], 0);
  return COMMON.map((k) => int(v[k]));
}

/** a tone's VA view -> { bytes: its VAP3 (Uint8Array, SIZE long; MFX off), dropped: what VARIA does not model of it } */
export function pack(view) {
  const dropped = [], vals = commonValues(view);
  const byIndex = Object.fromEntries(view.partials.map((p) => [p.index, p]));
  for (let n = 1; n <= 4; n++) vals.push(...partialValues(view, byIndex[n], dropped));
  const out = new Uint8Array(SIZE), dv = new DataView(out.buffer);
  for (let i = 0; i < 4; i++) out[i] = MAGIC.charCodeAt(i);
  const name = view.name || "";
  for (let i = 0; i < 16; i++) out[4 + i] = i < name.length ? (name.charCodeAt(i) < 128 ? name.charCodeAt(i) : 63) : 32;
  vals.forEach((x, i) => dv.setInt16(20 + 2 * i, x, true));
  return { bytes: out, dropped };
}

/** a .vap's name (trimmed) */
export const vapName = (vap) => String.fromCharCode(...vap.subarray(4, 20)).replace(/\s+$/, "");
