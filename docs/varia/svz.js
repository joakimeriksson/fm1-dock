// SPDX-License-Identifier: GPL-3.0-only
// Reads the tones of a .svz file (the ZEN-Core family's tone files: Zenology, and the instruments that save them),
// in the browser, and gives each tone's virtual-analog view: what a VA voice needs of it, decoded and labelled.
// Nothing here is a tone: the file the player picks is read where it is, and nothing of it leaves the browser.
//
//   readSvz(bytes)  -> { tones: [{ name, view, ... }] }      (view: vapatch.js pack() takes it)
//
// The container: "SVZa", version[2], product[6], pad[4], then a directory of (id[8] "xxxaZCOR", offset u32, length
// u32) up to the first chunk; a chunk is count u32, recordSize u32, headerSize u32, flags u32, CRC-32 u32[count], then
// the records. The tones are the PAT chunk's records, each starting with its 16-character name.
//
// LAYOUT below places each parameter the VA view reads twice: in a tone record (offset, bytes, signed) and in the
// tone's MIDI address map (the block's address, the offset in it, the nibbles, the value's bias), the published
// "Z-Core Tone" tables of Roland's FANTOM-06/07/08 MIDI Implementation, which b67.js reads SysEx dumps with. The value
// lists (enumerations) are that document's too. Only what VARIA plays is listed: no PCM, effects or other engines.

// a family of blocks: its record offsets (one per partial, or one), its MIDI blocks ([address, offset]) and fields
// [key, record offset, bytes, signed, MIDI offset, nibbles (1: a plain 7-bit byte), bias (MIDI value - bias = value)]
export const LAYOUT = {
  CMN: { svz: [0], mi: [[0x0000, 0]], f: [
    ["LEVEL", 20, 1, 0, 21, 1, 0], ["PIT_CRS", 25, 1, 1, 24, 1, 64], ["PIT_FINE", 26, 1, 1, 25, 1, 64],
    ["OCTAVE", 27, 1, 1, 26, 1, 64], ["ANALOG_FEEL", 29, 1, 0, 28, 1, 0], ["MONO_POLY", 30, 1, 0, 29, 1, 0],
    ["LEGATO_SW", 31, 1, 0, 30, 1, 0], ["PORTA_SW", 33, 1, 0, 32, 1, 0], ["PORTA_TIME", 38, 2, 0, 36, 4, 0],
    ["BEND_RANGE_UP", 40, 1, 0, 40, 1, 0], ["BEND_RANGE_DW", 41, 1, 0, 41, 1, 0]] },
  MFX: { svz: [64], mi: [[0x0100, 0]], f: [["TYPE", 0, 1, 0, 0, 1, 0], ["SW", 1, 1, 0, 1, 1, 0]] },
  PMT: { svz: [152, 164, 176, 188], mi: [[0x1000, 2], [0x1000, 11], [0x1000, 20], [0x1000, 29]], f: [
    ["PTL_SW", 0, 1, 0, 0, 1, 0], ["KRANGE_LO", 4, 1, 0, 1, 1, 0], ["KRANGE_UP", 5, 1, 0, 2, 1, 0],
    ["KFADE_LO", 6, 1, 0, 3, 1, 0], ["KFADE_UP", 7, 1, 0, 4, 1, 0], ["VRANGE_LO", 8, 1, 0, 5, 1, 0],
    ["VRANGE_UP", 9, 1, 0, 6, 1, 0], ["VFADE_LO", 10, 1, 0, 7, 1, 0], ["VFADE_UP", 11, 1, 0, 8, 1, 0]] },
  PTL: { svz: [200, 324, 448, 572], mi: [[0x2000, 0], [0x2100, 0], [0x2200, 0], [0x2300, 0]], f: [
    ["LEVEL", 0, 1, 0, 0, 1, 0], ["PIT_CRS", 2, 1, 1, 1, 1, 64], ["PIT_FINE", 3, 1, 1, 2, 1, 64],
    ["PIT_RND", 4, 2, 0, 3, 4, 0], ["PAN", 6, 1, 1, 7, 1, 64], ["PAN_RND", 8, 1, 0, 10, 1, 0],
    ["DELAY_MODE", 11, 1, 0, 13, 1, 0], ["DLY_TIME_SYNC", 12, 1, 0, 14, 1, 0], ["DLY_TIME_NOTE", 13, 1, 0, 15, 1, 0],
    ["DLY_TIME", 14, 2, 0, 16, 4, 0], ["RX_BEND", 18, 1, 0, 22, 1, 0], ["RX_EXPR", 19, 1, 0, 23, 1, 0],
    ["RX_HOLD", 20, 1, 0, 24, 1, 0], ["WAV_GAIN", 30, 1, 0, 40, 1, 0], ["FILTER_TYPE", 37, 1, 0, 49, 1, 0],
    ["CUTOFF", 40, 2, 0, 50, 4, 0], ["CUTOFF_KF", 42, 2, 1, 54, 4, 1024], ["CUTOFF_VSENS", 45, 1, 1, 59, 2, 128],
    ["RESO", 46, 2, 0, 61, 4, 0], ["LEVEL_VSENS", 53, 1, 1, 72, 2, 128]] },
  // the partial's four matrix controls: control c at + 12 (c - 1) in the record, + 9 (c - 1) in the block
  MCTL: { svz: [260, 384, 508, 632], mi: [[0x2000, 86], [0x2100, 86], [0x2200, 86], [0x2300, 86]], stride: [12, 9], f: [
    ["SRC", 0, 1, 0, 0, 1, 0], ["DST1", 1, 1, 0, 1, 1, 0], ["SENS1", 2, 1, 1, 2, 1, 64], ["DST2", 3, 1, 0, 3, 1, 0],
    ["SENS2", 4, 1, 1, 4, 1, 64], ["DST3", 5, 1, 0, 5, 1, 0], ["SENS3", 6, 1, 1, 6, 1, 64], ["DST4", 7, 1, 0, 7, 1, 0],
    ["SENS4", 8, 1, 1, 8, 1, 64]] },
  PENV: { svz: [696, 720, 744, 768], mi: [[0x2400, 0], [0x2500, 0], [0x2600, 0], [0x2700, 0]], f: [
    ["DEPTH", 0, 1, 1, 0, 2, 128], ["T1", 4, 2, 0, 8, 4, 0], ["T2", 6, 2, 0, 12, 4, 0], ["T3", 8, 2, 0, 16, 4, 0],
    ["T4", 10, 2, 0, 20, 4, 0], ["L0", 12, 2, 1, 24, 4, 1024], ["L1", 14, 2, 1, 28, 4, 1024],
    ["L2", 16, 2, 1, 32, 4, 1024], ["L3", 18, 2, 1, 36, 4, 1024], ["L4", 20, 2, 1, 40, 4, 1024]] },
  FENV: { svz: [792, 816, 840, 864], mi: [[0x2800, 0], [0x2900, 0], [0x2a00, 0], [0x2b00, 0]], f: [
    ["DEPTH", 0, 1, 1, 0, 1, 64], ["T1", 6, 2, 0, 8, 4, 0], ["T2", 8, 2, 0, 12, 4, 0], ["T3", 10, 2, 0, 16, 4, 0],
    ["T4", 12, 2, 0, 20, 4, 0], ["L0", 14, 2, 0, 24, 4, 0], ["L1", 16, 2, 0, 28, 4, 0], ["L2", 18, 2, 0, 32, 4, 0],
    ["L3", 20, 2, 0, 36, 4, 0], ["L4", 22, 2, 0, 40, 4, 0]] },
  AENV: { svz: [890, 906, 922, 938], mi: [[0x2c00, 0], [0x2d00, 0], [0x2e00, 0], [0x2f00, 0]], f: [
    ["T1", 0, 2, 0, 4, 4, 0], ["T2", 2, 2, 0, 8, 4, 0], ["T3", 4, 2, 0, 12, 4, 0], ["T4", 6, 2, 0, 16, 4, 0],
    ["L1", 8, 2, 0, 20, 4, 0], ["L2", 10, 2, 0, 24, 4, 0], ["L3", 12, 2, 0, 28, 4, 0]] },
  // the partial's two LFOs: LFO 2 at + 52 in the record, + 79 in the block; STEP: 16 signed steps
  LFO: { svz: [952, 1056, 1160, 1264], mi: [[0x3000, 0], [0x3200, 0], [0x3400, 0], [0x3600, 0]], stride: [52, 79], f: [
    ["form", 0, 1, 0, 0, 1, 0], ["rate_sync", 1, 1, 0, 1, 1, 0], ["rate_note", 2, 1, 0, 2, 1, 0],
    ["step_max", 3, 1, 0, 3, 1, 0], ["rate", 4, 2, 0, 4, 4, 0], ["ofst", 6, 1, 1, 8, 2, 128],
    ["rate_detn", 7, 1, 0, 10, 1, 0], ["delay", 8, 2, 0, 11, 4, 0], ["fade_mode", 11, 1, 0, 17, 1, 0],
    ["fade", 12, 2, 0, 18, 4, 0], ["key_trig", 14, 1, 0, 22, 1, 0], ["pit_depth", 15, 1, 1, 23, 2, 128],
    ["tvf_depth", 16, 1, 1, 25, 2, 128], ["tva_depth", 17, 1, 1, 27, 2, 128], ["pan_depth", 18, 1, 1, 29, 1, 64],
    ["phase_pos", 19, 1, 0, 30, 1, 0], ["step", 20, 16, 1, 31, 2, 128]] },
  EQ: { svz: [1368, 1384, 1400, 1416], mi: [[0x3800, 0], [0x3900, 0], [0x3a00, 0], [0x3b00, 0]], f: [
    ["LO_GAIN", 0, 2, 1, 0, 4, 1024], ["MID_GAIN", 2, 2, 1, 4, 4, 1024], ["HI_GAIN", 4, 2, 1, 8, 4, 1024],
    ["LO_FREQ", 6, 2, 0, 12, 4, 0], ["MID_FREQ", 8, 2, 0, 16, 4, 0], ["HI_FREQ", 10, 2, 0, 20, 4, 0],
    ["MID_Q", 12, 1, 0, 24, 2, 0], ["SW", 13, 1, 0, 26, 1, 0]] },
  // (RND_PIT_VAL: in the address map a two-nibble field the tables call reserved; seen to carry the value in dumps)
  SCMN: { svz: [1432], mi: [[0x3c00, 0]], f: [
    ["UNISON_SW", 0, 1, 0, 0, 1, 0], ["UNISON_SIZE", 1, 1, 0, 1, 1, 0], ["UNISON_DETN", 2, 1, 0, 2, 1, 0],
    ["BEND_RANGE_FINE_UP", 4, 1, 0, 3, 1, 0], ["BEND_RANGE_FINE_DW", 5, 1, 0, 4, 1, 0], ["RND_PIT_VAL", 6, 1, 0, 5, 2, 0]] },
  SPMT: { svz: [1452], mi: [[0x3d00, 0]], f: [
    ["STRUCT12", 0, 1, 0, 0, 1, 0], ["STRUCT34", 1, 1, 0, 1, 1, 0], ["RING12_LEVEL", 4, 1, 0, 2, 1, 0],
    ["RING34_LEVEL", 5, 1, 0, 3, 1, 0], ["RING_OSC1_LEVEL", 6, 1, 0, 4, 1, 0], ["RING_OSC2_LEVEL", 7, 1, 0, 5, 1, 0],
    ["RING_OSC3_LEVEL", 8, 1, 0, 6, 1, 0], ["RING_OSC4_LEVEL", 9, 1, 0, 7, 1, 0], ["XMOD12_DEPTH", 12, 2, 0, 8, 4, 0],
    ["XMOD34_DEPTH", 14, 2, 0, 12, 4, 0], ["XMOD_OSC1_LEVEL", 16, 1, 0, 16, 1, 0], ["XMOD_OSC2_LEVEL", 17, 1, 0, 17, 1, 0],
    ["XMOD_OSC3_LEVEL", 18, 1, 0, 18, 1, 0], ["XMOD_OSC4_LEVEL", 19, 1, 0, 19, 1, 0], ["PTL_PHS_LOCK", 20, 1, 0, 20, 1, 0],
    ["XMOD2_12_DEPTH", 21, 1, 0, 21, 1, 0], ["XMOD2_34_DEPTH", 22, 1, 0, 22, 1, 0]] },
  // (VCF_GC is not in the address map: a SysEx dump leaves it 0)
  SPTL: { svz: [1488, 1524, 1560, 1596], mi: [[0x3e00, 0], [0x3f00, 0], [0x4000, 0], [0x4100, 0]], f: [
    ["OSC_TYPE", 0, 1, 0, 0, 1, 0], ["VA_FORM", 1, 1, 0, 1, 1, 0], ["PW", 4, 1, 0, 6, 1, 0],
    ["PWM_DEPTH", 5, 1, 1, 7, 1, 64], ["SSAW_DETUNE", 6, 1, 0, 8, 1, 0], ["HPF_CUTOFF", 8, 2, 0, 10, 4, 0],
    ["FILTER_MODE", 10, 1, 0, 14, 1, 0], ["FILTER_SLOPE", 11, 1, 0, 15, 1, 0], ["ADSR_ENV_SW", 12, 1, 0, 16, 1, 0],
    ["FAT", 13, 1, 0, 17, 1, 0], ["VCF_TYPE", 14, 1, 0, 18, 1, 0], ["OSC_ATT", 15, 1, 0, 19, 2, 0],
    ["CUTOFF_KF_BP", 16, 1, 0, 21, 1, 0], ["VCF_GC", 23, 1, 0, null, 1, 0]] },
};
export const NAME_LEN = 16;

// value lists, as the MIDI Implementation gives them (VCF_TYPE's four models in VARIA's own names)
const NOTES = ["1/64T", "1/64", "1/32T", "1/32", "1/16T", "1/32.", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.",
  "1/4", "1/2T", "1/4.", "1/2", "1T", "1/2.", "1", "2T", "1.", "2", "4"];
const OFF_ON = ["OFF", "ON"];
const CCS = Array.from({ length: 95 }, (_, i) => `CC${String(i + 1).padStart(2, "0")}`).filter((c) => c !== "CC32");
export const ENUMS = {
  OSC_TYPE: ["PCM", "VA", "PCM-Sync", "SuperSAW", "Noise"],
  VA_FORM: ["SAW", "SQR", "TRI", "SIN", "RAMP", "JUNO", "TRI2", "TRI3", "SIN2"],
  FILTER_MODE: ["TVF", "VCF"],
  FILTER_TYPE: ["OFF", "LPF", "BPF", "HPF", "PKG", "LPF2", "LPF3"],
  FILTER_SLOPE: ["-12", "-18", "-24 [dB/Oct]"],
  VCF_TYPE: ["VCF1", "JP", "MG", "P5"],
  DELAY_MODE: ["NORMAL", "HOLD", "KEYOFF-NORMAL", "KEYOFF-DECAY"],
  DLY_TIME_NOTE: NOTES.slice(0, 22),
  form: ["SIN", "TRI", "SAW-UP", "SAW-DW", "SQR", "RND", "TRP", "S&H", "CHS", "VSIN", "STEP"],
  rate_sync: OFF_ON,
  rate_note: NOTES,
  fade_mode: ["ON-IN", "ON-OUT", "OFF-IN", "OFF-OUT"],
  SRC: ["OFF", ...CCS, "BEND", "AFT", "SYS-CTRL1", "SYS-CTRL2", "SYS-CTRL3", "SYS-CTRL4", "VELOCITY", "KEYFOLLOW",
    "TEMPO", "LFO1", "LFO2", "PIT-ENV", "TVF-ENV", "TVA-ENV"],
  DST: ["OFF", "PCH", "CUT", "RES", "LEV", "PAN", "CHO", "REV", "PIT-LFO1", "PIT-LFO2", "TVF-LFO1", "TVF-LFO2", "TVA-LFO1",
    "TVA-LFO2", "PAN-LFO1", "PAN-LFO2", "LFO1-RATE", "LFO2-RATE", "PIT-ATK", "PIT-DCY", "PIT-REL", "TVF-ATK", "TVF-DCY",
    "TVF-REL", "TVA-ATK", "TVA-DCY", "TVA-REL", "PMT", "FXM", "MFX-CTRL1", "MFX-CTRL2", "MFX-CTRL3", "MFX-CTRL4", "PW",
    "PWM", "FAT", "XMOD", "LFO1_STEP", "LFO2_STEP", "SSAW-DETN", "PIT_DEPTH", "TVF-DEPTH", "TVA-DEPTH", "XMOD2", "ATT",
    "RING-OSC1-LEV", "RING-OSC2-LEV", "XMOD-OSC1-LEV", "XMOD-OSC2-LEV"],
  STRUCT: ["OFF", "SYNC", "RING", "XMOD", "XMOD2"],
  PTL_PHS_LOCK: OFF_ON,
  MONO_POLY: ["MONO", "POLY"],
};
// OSC_TYPE values a VA voice can play (the others play samples)
export const SYNTHESISED = ["VA", "SuperSAW", "Noise"];

const lab = (list, v) => ({ value: v, label: v >= 0 && v < list.length ? list[v] : null });

/** a tone's name from its first 16 bytes (as text: ASCII, anything else U+FFFD; trailing blanks trimmed) */
export function toneName(b) {
  let s = "";
  for (let i = 0; i < NAME_LEN; i++) s += b[i] < 128 ? String.fromCharCode(b[i]) : "�";
  return s.replace(/[ \t\n\r\x0b\x0c\x1c-\x1f]+$/, "");
}

/** The VA view of a tone, from get(family, instance, key, extra): the parameter's value (an array of 16 bytes for
 *  a step sequence). The shape is the one vapatch.js packs: common, voice, structure, four partials. */
export function vaView(name, get, mfx = null) {
  const pick = (fam, n, keys, extra = 0) => Object.fromEntries(keys.map((k) => [k, get(fam, n, k, extra)]));
  const partials = [];
  for (let n = 0; n < 4; n++) {
    const osc = pick("SPTL", n, ["PW", "PWM_DEPTH", "SSAW_DETUNE", "FAT", "OSC_ATT"]);
    osc.OSC_TYPE = lab(ENUMS.OSC_TYPE, get("SPTL", n, "OSC_TYPE"));
    osc.VA_FORM = lab(ENUMS.VA_FORM, get("SPTL", n, "VA_FORM"));
    osc.WAV_GAIN = get("PTL", n, "WAV_GAIN");
    const filter = pick("PTL", n, ["CUTOFF", "RESO", "CUTOFF_KF", "CUTOFF_VSENS"]);
    Object.assign(filter, pick("SPTL", n, ["HPF_CUTOFF", "CUTOFF_KF_BP", "VCF_GC", "ADSR_ENV_SW"]));
    filter.FILTER_MODE = lab(ENUMS.FILTER_MODE, get("SPTL", n, "FILTER_MODE"));
    filter.FILTER_TYPE = lab(ENUMS.FILTER_TYPE, get("PTL", n, "FILTER_TYPE"));
    filter.FILTER_SLOPE = lab(ENUMS.FILTER_SLOPE, get("SPTL", n, "FILTER_SLOPE"));
    filter.VCF_TYPE = lab(ENUMS.VCF_TYPE, get("SPTL", n, "VCF_TYPE"));
    const lfo = (k) => {
      const o = pick("LFO", n, ["rate", "delay", "fade", "key_trig", "ofst", "pit_depth", "tvf_depth", "tva_depth",
        "pan_depth", "phase_pos", "rate_detn", "step_max"], k);
      for (const e of ["form", "rate_sync", "rate_note", "fade_mode"]) o[e] = lab(ENUMS[e], get("LFO", n, e, k));
      o.step = Array.from(get("LFO", n, "step", k), (x) => (x & 255).toString(16).padStart(2, "0")).join("");
      return o;
    };
    const matrix = [0, 1, 2, 3].map((c) => ({
      src: lab(ENUMS.SRC, get("MCTL", n, "SRC", c)),
      dst: [1, 2, 3, 4].map((k) => ({ dst: lab(ENUMS.DST, get("MCTL", n, `DST${k}`, c)), sens: get("MCTL", n, `SENS${k}`, c) })),
    }));
    const kind = osc.OSC_TYPE.label;
    partials.push({
      index: n + 1,
      on: !!get("PMT", n, "PTL_SW"),
      synthesised: SYNTHESISED.includes(kind),
      osc,
      pitch: pick("PTL", n, ["PIT_CRS", "PIT_FINE", "PIT_RND", "RX_BEND"]),
      amp: pick("PTL", n, ["LEVEL", "PAN", "PAN_RND", "LEVEL_VSENS", "RX_EXPR", "RX_HOLD"]),
      filter,
      penv: pick("PENV", n, ["DEPTH", "T1", "T2", "T3", "T4", "L0", "L1", "L2", "L3", "L4"]),
      fenv: pick("FENV", n, ["DEPTH", "T1", "T2", "T3", "T4", "L0", "L1", "L2", "L3", "L4"]),
      aenv: pick("AENV", n, ["T1", "T2", "T3", "T4", "L1", "L2", "L3"]),
      eq: pick("EQ", n, ["SW", "LO_GAIN", "LO_FREQ", "MID_GAIN", "MID_FREQ", "MID_Q", "HI_GAIN", "HI_FREQ"]),
      delay: { DELAY_MODE: lab(ENUMS.DELAY_MODE, get("PTL", n, "DELAY_MODE")), DLY_TIME_SYNC: get("PTL", n, "DLY_TIME_SYNC"),
        DLY_TIME_NOTE: lab(ENUMS.DLY_TIME_NOTE, get("PTL", n, "DLY_TIME_NOTE")), DLY_TIME: get("PTL", n, "DLY_TIME") },
      range: pick("PMT", n, ["KRANGE_LO", "KRANGE_UP", "KFADE_LO", "KFADE_UP", "VRANGE_LO", "VRANGE_UP", "VFADE_LO", "VFADE_UP"]),
      lfo1: lfo(0),
      lfo2: lfo(1),
      matrix,
    });
  }
  const common = pick("CMN", 0, ["LEVEL", "OCTAVE", "PIT_CRS", "PIT_FINE", "LEGATO_SW", "PORTA_SW", "PORTA_TIME",
    "BEND_RANGE_UP", "BEND_RANGE_DW", "ANALOG_FEEL"]);
  common.MONO_POLY = lab(ENUMS.MONO_POLY, get("CMN", 0, "MONO_POLY"));
  const structure = pick("SPMT", 0, ["RING12_LEVEL", "RING34_LEVEL", "RING_OSC1_LEVEL", "RING_OSC2_LEVEL",
    "RING_OSC3_LEVEL", "RING_OSC4_LEVEL", "XMOD12_DEPTH", "XMOD34_DEPTH", "XMOD_OSC1_LEVEL", "XMOD_OSC2_LEVEL",
    "XMOD_OSC3_LEVEL", "XMOD_OSC4_LEVEL", "XMOD2_12_DEPTH", "XMOD2_34_DEPTH"]);
  structure.pair12 = lab(ENUMS.STRUCT, get("SPMT", 0, "STRUCT12"));
  structure.pair34 = lab(ENUMS.STRUCT, get("SPMT", 0, "STRUCT34"));
  structure.PTL_PHS_LOCK = lab(ENUMS.PTL_PHS_LOCK, get("SPMT", 0, "PTL_PHS_LOCK"));
  const on = partials.filter((p) => p.on);
  return {
    name,
    common,
    voice: pick("SCMN", 0, ["UNISON_SW", "UNISON_SIZE", "UNISON_DETN", "RND_PIT_VAL", "BEND_RANGE_FINE_UP", "BEND_RANGE_FINE_DW"]),
    structure,
    partials,
    playable: on.some((p) => p.synthesised),
    // what VARIA leaves out: partials that play samples, and the tone's effect
    pcm: on.filter((p) => !p.synthesised).length,
    mfx: mfx ? !!(mfx.SW && mfx.TYPE) : false,
  };
}

const field = (fam, key) => {
  const f = LAYOUT[fam].f.find((x) => x[0] === key);
  if (!f) throw new Error(`no field ${fam}.${key}`);
  return f;
};

/** a tone record's getter: little-endian values at the LAYOUT's record offsets */
export function recordGetter(rec) {
  const dv = new DataView(rec.buffer, rec.byteOffset, rec.byteLength);
  return (fam, n, key, extra = 0) => {
    const L = LAYOUT[fam], [, off, bytes, signed] = field(fam, key);
    const at = L.svz[n] + off + (L.stride ? L.stride[0] * extra : 0);
    if (bytes === 16) return rec.subarray(at, at + 16);
    if (at + bytes > rec.length) return 0;
    if (bytes === 2) return signed ? dv.getInt16(at, true) : dv.getUint16(at, true);
    return signed ? dv.getInt8(at) : dv.getUint8(at);
  };
}

/** a tone record -> { name, view } */
export function toneFromRecord(rec) {
  const name = toneName(rec), get = recordGetter(rec);
  return { name, view: vaView(name, get, { SW: get("MFX", 0, "SW"), TYPE: get("MFX", 0, "TYPE") }) };
}

const u32 = (d, o) => (d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (d[o + 3] << 24)) >>> 0;
const ascii = (d, a, b) => String.fromCharCode(...d.subarray(a, b));

/** a .svz's chunks: [{ id, records: [Uint8Array] }] (fixed-size chunks only; the others are skipped) */
export function svzChunks(d) {
  if (ascii(d, 0, 4) !== "SVZa") throw new Error("not a .svz file (it does not start with SVZa)");
  const dir = [];
  let off = 16, first = d.length;
  while (off + 16 <= first) {
    const id = ascii(d, off, off + 8);
    if (!id.endsWith("ZCOR")) break;
    const co = u32(d, off + 8), cl = u32(d, off + 12);
    dir.push({ id, co, cl });
    first = Math.min(first, co);
    off += 16;
  }
  if (!dir.length) throw new Error("this .svz has no ZEN-Core chunks");
  return dir.map(({ id, co, cl }) => {
    if (co + cl > d.length) throw new Error(`${id}: the file is cut short`);
    const c = d.subarray(co, co + cl), count = u32(c, 0), size = u32(c, 4), hdr = u32(c, 8), flags = u32(c, 12);
    const records = [];
    if (size && hdr === 16 + 4 * count && hdr + count * size <= cl)
      for (let i = 0; i < count; i++) records.push(c.subarray(hdr + i * size, hdr + (i + 1) * size));
    return { id, size, flags, records };
  });
}

/** a .svz's bytes -> { product, tones: [{ name, view, index }] } (the PAT chunk's tones; none if it has none) */
export function readSvz(bytes) {
  const d = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  const pat = svzChunks(d).find((c) => c.id.startsWith("PAT"));
  const product = ascii(d, 6, 12).replace(/\0+$/, "");
  if (!pat) return { product, tones: [] };
  if (pat.size < 1632) throw new Error(`its tones are ${pat.size} bytes, not ZEN-Core tones`);
  // Only plain, readable tones are imported. A tone chunk marked in any way (its flags not 0) or a tone whose name is
  // not plain text is taken as protected or not in a readable form, and the whole file is refused: VARIA unlocks nothing.
  const plainName = (r) => r.subarray(0, 16).every((b) => b === 0 || (b >= 0x20 && b < 0x7f));
  if (pat.flags !== 0 || !pat.records.every(plainName))
    throw new Error("this file's tones are protected or not in a readable form: VARIA can't import them");
  return { product, tones: pat.records.map((r, index) => ({ index, ...toneFromRecord(r) })) };
}
