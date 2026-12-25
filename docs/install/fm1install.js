// SPDX-License-Identifier: GPL-3.0-only
// "Install on my FM-1" for the pages of fm1-dock, FM-1 SID and Scintilla (all on joakimeriksson.github.io, so
// they share this file and the packages next to it). The packages are the latest GitHub releases, copied into
// this site's fw/ by .github/workflows/pages.yml (tools/site_packages.py) with fw/index.json: GitHub does not let
// a page download a release asset itself. The page checks its copy against the SHA-256 GitHub gave for the
// release asset, and the package itself as tools/fm1_install.py does (identity, update loader, every file's CRC).
// The update is Felucca's fm1ota.js (hugelton/Felucca 727f272, Felucca 1.0; with the SMK-37's names and checks), over
// WebMIDI: Chrome or Edge. On an SMK-37 (Pro, Elite, MKE-P37, Starrykey 37 Play) the button installs the package for
// that keyboard (index.json's variants, by model), never the FM-1's.
//
//   <div data-fm1-install="fm1-sid"></div>             a whole firmware
//   <div data-fm1-add="fm1-sid"></div>                 a module into the fm1-dock on the FM-1 (addButton)
//   <div data-fm1-tunes></div>                         C64 tunes to FM-1 SID on the FM-1 (tuneButtons)
// installButton and addButton take opts.ask (text -> Promise<bool>; confirm() when not given) and opts.onDone; while an
// install runs, its element has data-busy="1". The catalog on fm1-dock's page uses inspectDevice, addModule and
// removeModule with its own buttons, backupPresets, restorePresets and deletePresets for its Presets, and
// importFile for a synth's own files.
//   <script type="module">
//     import { installButton } from "/fm1-dock/install/fm1install.js";
//     for (const el of document.querySelectorAll("[data-fm1-install]")) installButton(el, el.dataset.fm1Install);
//   </script>
import { Updater, sameKeyboard } from "./fm1ota.js";
import { pairPorts, looksOurs } from "./ports.js";
import { Dock, CMD, moduleInfo, hbkPack, hbkUnpack, isAdded } from "../dock.js";

const SITE = new URL("../", import.meta.url);           // fm1-dock's site: fw/ is there
const BLOCKS = 20, BLK = 0x30, KEEP = 0x2F;
const LOADER_MARK = "FELUCCA-LOADER-1";
const IS_OTA = (id) => /^ota-/i.test(id.model);
const OUR_LOADER = (id) => /^ota-(FM-1|SMK-37 Pro|SMK-37 Elite|MKE-P37)_9\d\d$/i.test(id.text);   // Felucca's and fm1-dock's
const SMK_FAMILY = /^(SMK-37[ +].*|MKE-P37|STARRYKEY-37.*)$/i;   // (the Starrykey 37 Play takes the SMK-37 Pro's)

// what the pages call them, and what each keeps over an install
export const FIRMWARES = {
  "fm1-dock": { name: "fm1-dock", keeps: "Your added synths, settings and presets stay.",
    // the packages to pick from (index.json's entry and its "packs"); smk: what the SMK-37's package has, if not the same
    packs: [
      { id: "", label: "Standard", has: "CS-1, Scintilla and OberVave built in", why: "The usual start: three synths ready to play." },
      { id: "analog", label: "Analog pack", has: "CS-1, Scintilla, OberVave and PROPHET built in",
        why: "The analog-style polysynths, PROPHET included. FM-1 only." },
      { id: "digital", label: "Digital pack", has: "FM6, ARTIHIVE and GATOR built in", smk: "FM6, ARTIHIVE and KEYS built in",
        why: "FM pianos and bells, the hive and the drum machine." },
      { id: "klingklang", label: "KLINGKLANG", has: "KLINGKLANG built in: MINIMOOG, VOCODER, POLYMOOG and ROBODRUMS",
        why: "Starts in KLINGKLANG with its song MASCHINEN-ZEIT: SEL four times, GLO, PLAY. From 1.1." },
      { id: "empty", label: "Empty dock", has: "Only the sine built in",
        why: "Only the synths you pick, from the catalog. From 0.10 the most room for add-ons (780 KiB on the FM-1, 760 on the SMK-37); in 0.9 the same room as Standard (#107)." },
    ] },
  "fm1-sid": { name: "FM-1 SID", keeps: "" },
  "scintilla": { name: "Scintilla", keeps: "" },
};

// ------------------------------------------------------------------ the package ---

// the package identity ("FM-1_921"): one marker byte after each of the first 20 blocks
export function productOf(raw) {
  let s = "";
  for (let i = 0; i < BLOCKS; i++) {
    const m = raw[i * BLK + KEEP];
    if (m !== 0x7D) s += String.fromCharCode((m - i - 1) & 0xFF);
  }
  return s;
}

// the image the FM-1 reads during an update: the package without the 20 marker bytes
export function logicalImage(raw) {
  const out = new Uint8Array(raw.length - BLOCKS);
  for (let i = 0; i < BLOCKS; i++) out.set(raw.subarray(i * BLK, i * BLK + KEEP), i * KEEP);
  out.set(raw.subarray(BLOCKS * BLK), BLOCKS * KEEP);
  return out;
}

function crc16(d, crc = 0) {                        // CRC-16/XMODEM, as the package and the FM-1 use
  for (const b of d) {
    crc ^= b << 8;
    for (let k = 0; k < 8; k++) crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xFFFF : (crc << 1) & 0xFFFF;
  }
  return crc;
}

function dec(b) {                                   // JieLi's ENC stream cipher (its own inverse)
  const out = Uint8Array.from(b);
  let key = 0xFFFF;
  for (let i = 0; i < out.length; i++) {
    out[i] ^= key & 0xFF;
    key = ((key << 1) ^ (key & 0x8000 ? 0x1021 : 0)) & 0xFFFF;
  }
  return out;
}

const u16 = (b, o) => b[o] | (b[o + 1] << 8);
const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;

// what is wrong with the update image (header, file list, each file's CRC), or null: the FM-1 only checks the
// loader before it rewrites the firmware, so a damaged file is caught here (tools/fm1_install.py package_damage)
export function packageDamage(image) {
  if (image.length < 0x40) return "too short";
  const hdr = dec(image.subarray(0, 0x40));
  if (crc16(hdr.subarray(2, 0x40)) !== u16(hdr, 0)) return "header CRC";
  const count = u16(hdr, 8);
  if (count < 1 || count > 8 || image.length < 0x40 + 0x50 * count) return "file list";
  const list = image.subarray(0x40, 0x40 + 0x50 * count);
  if (crc16(list) !== u16(hdr, 2)) return "file list CRC";
  for (let i = 0; i < count; i++) {
    const e = dec(list.subarray(i * 0x50, (i + 1) * 0x50));
    const off = u32(e, 8), size = u32(e, 12);
    const name = new TextDecoder().decode(e.subarray(0x40, 0x50)).split("\0")[0];
    if (off + size > image.length) return `${name}: cut short`;
    if (crc16(image.subarray(off, off + size)) !== u16(e, 4)) return `${name}: CRC`;
  }
  return null;
}

async function sha256hex(bytes) {
  const h = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  return [...h].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function hasLoader(raw) {
  const mark = new TextEncoder().encode(LOADER_MARK);
  outer: for (let i = 0; i + mark.length <= raw.length; i++) {
    for (let k = 0; k < mark.length; k++) if (raw[i + k] !== mark[k]) continue outer;
    return true;
  }
  return false;
}

function fail(code, msg) { const e = new Error(msg); e.code = code; return e; }

// a package's bytes, checked: -> { product, image }
export async function checkPackage(raw, entry) {
  if (entry.sha256 && await sha256hex(raw) !== entry.sha256)
    throw fail("badpkg", `${entry.file} is not the release's file (SHA-256 differs)`);
  if (raw.length < BLOCKS * BLK) throw fail("badpkg", `${entry.file}: too short`);
  const product = productOf(raw);
  if (!/^[^_]+_\d+$/.test(product) || (entry.product && product !== entry.product))
    throw fail("badpkg", `${entry.file}: identity ${product}`);
  if (!hasLoader(raw)) throw fail("badpkg", `${entry.file}: no update loader in it`);
  const image = logicalImage(raw);
  const bad = packageDamage(image);
  if (bad) throw fail("badpkg", `${entry.file}: ${bad}`);
  return { product, image };
}

// fw/index.json: { firmwares: { id: { name, version, tag, file, sha256, size, product, release,
//   variants: { "SMK-37 Pro": { file, sha256, size, product }, ... } } } }: variants are the SMK-37 models' packages
let catalogue = null;
export function catalog() {
  catalogue ||= fetch(new URL("fw/index.json", SITE), { cache: "no-cache" }).then((r) => {
    if (!r.ok) throw new Error(`fw/index.json: HTTP ${r.status}`);
    return r.json();
  }).catch((e) => { catalogue = null; throw e; });
  return catalogue;
}

// the catalogue entry for the device on midi (running, or in update mode): the FM-1's, or its SMK-37 model's
export async function entryFor(midi, entry) {
  const up = new Updater(midi);
  const dev = await up.find();
  if (!dev) throw up.missing("FM-1 not found");
  dev.link.close();
  const model = dev.id.model.replace(/^ota-/i, "");
  if (!SMK_FAMILY.test(model)) return entry;
  const v = entry.variants || {};
  const e = v[model] || (/^STARRYKEY/i.test(model) ? v["SMK-37 Pro"] : null);
  if (!e || !sameKeyboard(e.product.split("_")[0], model)) throw fail("nosmk", model);
  return { ...entry, ...e };
}

export async function loadPackage(entry) {
  const r = await fetch(new URL("fw/" + entry.file, SITE));
  if (!r.ok) throw fail("badpkg", `${entry.file}: HTTP ${r.status}`);
  return checkPackage(new Uint8Array(await r.arrayBuffer()), entry);
}

export async function loadModule(entry) {
  const r = await fetch(new URL("fw/" + entry.file, SITE));
  if (!r.ok) throw fail("badpkg", `${entry.file}: HTTP ${r.status}`);
  const blob = new Uint8Array(await r.arrayBuffer());
  if (entry.sha256 && await sha256hex(blob) !== entry.sha256) throw fail("badpkg", `${entry.file}: SHA-256 differs`);
  const info = moduleInfo(blob);
  if (info.abi !== entry.abi) throw fail("badpkg", `${entry.file}: ABI ${info.abi}`);
  return { blob, info };
}

// ------------------------------------------------------------------ the install ---

// fm1-dock keeps add-ons in the room its image leaves (dock.c room): an update writes up to the package's end, as its
// JLFS says (app_area_head's block, then the cfg dir), 4 KiB up (ota.c ota_area_end; tools/fm1_install.py package_end)
function sfc(b, base, key = 0x980F) {             // the app area's SFC cipher (its own inverse), base: b's offset in it
  const out = Uint8Array.from(b);
  for (let i = 0; i < out.length; i += 32) {
    let k = (key ^ ((base + i) >>> 2)) & 0xFFFF;
    for (let j = i; j < Math.min(i + 32, out.length); j++) {
      out[j] ^= k & 0xFF;
      k = ((k << 1) ^ (k & 0x8000 ? 0x1021 : 0)) & 0xFFFF;
    }
  }
  return out;
}
const same = (b, s) => [...s].every((c, i) => b[i] === c.charCodeAt(0));
export function packageEnd(image) {
  const hdr = dec(image.subarray(0, 0x40));
  let fl = null;
  for (let i = 0; i < u16(hdr, 8) && 0x90 + i * 0x50 <= image.length; i++) {
    const e = dec(image.subarray(0x40 + i * 0x50, 0x90 + i * 0x50));
    if (u16(e, 0) === 0) fl = image.subarray(u32(e, 8), u32(e, 8) + u32(e, 12));
  }
  if (!fl || fl.length < 0x4100) return 0x93000;
  const top = u32(sfc(fl.subarray(0x4060, 0x4120), 0x60), 4) === 0x9D000 ? 0x70000 : 0x93000;   // (the SMK-37's VM region)
  const h = sfc(fl.subarray(0x4000, 0x4020), 0);
  if (crc16(h.subarray(2, 32)) !== u16(h, 0) || !same(h.subarray(16), "app_area_head\0")) return top;
  const blk = u32(h, 8), c0 = blk & ~31;
  if (0x4000 + c0 + 64 > fl.length) return top;
  const c = sfc(fl.subarray(0x4000 + c0, 0x4000 + c0 + 64), c0).subarray(blk & 31);
  if (crc16(c.subarray(2, 32)) !== u16(c, 0) || !same(c.subarray(16), "cfg\0")) return top;
  return Math.min(top, ((0x4000 + blk + u32(c, 8) + 0xFFF) & ~0xFFF) >>> 0);
}

// the top of the image's room on each board (ota.c OTA_APP_HI): an update with M-VAVE's loader, or one whose end the
// running fm1-dock cannot tell, is taken to write all of it, so fm1-dock refuses it over any add-on below
export const ROOM_TOP = { fm1: 0x93000, smk37: 0x70000 };
export const boardOfModel = (model) => (SMK_FAMILY.test(String(model || "").replace(/^ota-/i, "")) ? "smk37" : "fm1");
const flashOf = (m) => m.at - 0x02000000 + 0x4000;        // (XIP -> flash, as ota.c ota_addons_below)
// LIST's added modules (dock.js modules()) that an image ending at end (a flash offset) would write over
export const addonsBelow = (mods, end) => mods.filter((m) => isAdded(m) && m.at && flashOf(m) >= 0x4000 && flashOf(m) < end);

// the add-ons of the fm1-dock on midi that pkg's image would reach (their names); [] for none, or no fm1-dock answering,
// or one with none in an image's room (0.9 and before). (A port that will not open: none; the FM-1 refuses such a
// package itself too, ota.c ota_keep_check.) end: the image's end, if not pkg's own (ROOM_TOP: any other firmware)
export async function addonsInTheWay(midi, pkg, end = null) {
  let found = null;
  try { found = await findDock(midi); } catch (_) { return []; }
  if (!found) return [];
  try {
    return addonsBelow(await found.dock.modules(), end || packageEnd(pkg.image)).map((m) => m.name);
  } finally { found.dock.close(); }
}

// add-ons out of the fm1-dock on midi, by name (the caller has asked first): DELETE each, as removeModule does, the data
// packs last. One whose removal restarts the unit (BLUETOOTH, BIG SCREEN, PLAY) is waited for. The presets in the banks
// stay. progress(done, of, name). -> the names still on the unit afterwards ([]: all gone)
export async function removeAddons(midi, names, progress = () => {}) {
  let found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const again = async () => {                  // (after a restart: its USB may go away for a moment)
    for (let t = 0; t < 8 && !found; t++) { await sleep(1500); found = await findDock(midi); }
    if (!found) throw fail("nodock", "");
  };
  try {
    const todo = (await found.dock.modules()).filter((m) => isAdded(m) && names.includes(m.name))
      .sort((a, b) => (a.kind === "pack") - (b.kind === "pack"));
    for (let i = 0; i < todo.length; i++) {
      const m = todo[i];
      progress(i, todo.length, m.name);
      if (!found) await again();
      const st = await found.dock.command(CMD.DELETE, m.name);
      if (st !== "done" && st !== "not found") throw fail("remove", `${m.name}: ${st}.`);
      if (m.kind === "bluetooth" || m.kind === "big screen" || m.kind === "play") {   // (D_DELETE: the unit restarts without it)
        found.dock.close();
        found = null;
        await sleep(3500);
      }
    }
    progress(todo.length, todo.length, "");
    if (!found) await again();
    return (await found.dock.modules()).filter((m) => isAdded(m) && names.includes(m.name)).map((m) => m.name);
  } finally { if (found) found.dock.close(); }
}

// the whole update on the FM-1 found on midi: a running firmware is updated (ask(text) confirms it first), an
// FM-1 left in update mode by an install that was cut off is finished. step(kind, value) as fm1ota.js's.
// Add-ons in the way: an error "addons" with names (what to remove; the page offers to) and board; "addonsnodock" when
// the FM-1 refused it but fm1-dock did not answer the page (the USB rescue), so nothing can be listed or removed here.
export async function installOn(midi, pkg, name, ask, step) {
  const up = new Updater(midi);
  const dev = await up.find((id) => !IS_OTA(id));
  if (dev) {
    dev.link.close();
    const board = boardOfModel(dev.id.model);
    const inWay = await addonsInTheWay(midi, pkg);
    if (inWay.length) throw inTheWay(inWay, board);
    if (!await ask(`Install ${name} on the FM-1? It runs ${dev.id.text} now.`)) return null;
    try {
      return await up.install(pkg.image, pkg.product, step);
    } catch (e) {
      if (e.code !== "addons") throw e;
      // the FM-1 refused it itself (its own check: one whose end it cannot tell takes all of the image's room): what to
      // remove is then every add-on there, if fm1-dock answers; it does not in the USB rescue (OCT− at power-on)
      await sleep(1500);
      let found = null;
      try { found = await findDock(midi); } catch (_) { /* (none) */ }
      if (!found) throw fail("addonsnodock", "");
      let all;
      try { all = addonsBelow(await found.dock.modules(), ROOM_TOP[board]).map((m) => m.name); } finally { found.dock.close(); }
      if (all.length) throw inTheWay(all, board);
      throw fail("addonshidden", "");            // (its table has one in the way that it does not list: a damaged one)
    }
  }
  const ota = await up.find(IS_OTA);
  if (!ota) throw up.missing("FM-1 not found");
  ota.link.close();
  if (!OUR_LOADER(ota.id))           // another firmware's update loader (M-VAVE's): its image layout may differ
    throw fail("foreign", ota.id.text);
  if (!await ask(`The FM-1 is in update mode: an install was cut off. Finish it with ${name}?`)) return null;
  if (!await up.resume(pkg.image, step, pkg.product)) throw fail("stopped", "");
  return pkg.product;
}

function inTheWay(names, board) {
  const e = fail("addons", `${names.join(", ")}.`);
  return Object.assign(e, { names, board });
}

// the FM-1 on midi that runs fm1-dock (it answers HELLO): { dock, hello } or null; its ports paired as ports.js does
// (Windows may name its input and output apart), MIDI ports of other names left alone; prefer: the { input, output }
// that answered the updater's handshake, asked first whatever its name (a name of no FM-1's, as macOS may keep)
export async function findDock(midi, prefer = null) {
  const pairs = pairPorts(midi.inputs, midi.outputs).filter(looksOurs).slice(0, 6);   // (paired names first)
  if (prefer && !pairs.some((p) => p.input === prefer.input && p.output === prefer.output)) pairs.unshift(prefer);
  for (const p of pairs) {
    const dock = new Dock(p.input, p.output);
    try { return { dock, hello: await dock.hello() }; } catch (_) { dock.close(); }
  }
  return null;
}

// a module into the fm1-dock on the FM-1 (ask(text) confirms it first): BEGIN, the data, COMMIT, as the console's
// Deploy; the modules there and the settings stay. packs: the data packs it uses ({ blob, info } each, as mod): those
// not on the unit yet (or older there) go in with it, after one question, the bigger first (README "Data packs": the
// bigger one takes the plain area). The room is asked for all of them before anything is sent; if one after the first
// fails, what this call added is deleted again, so a synth is not left without its pack.
// progress(0..1 over all of it, text). -> the module's name, or null when cancelled
export async function addModule(midi, mod, ask, progress, packs = []) {
  let found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const sec = (n) => Math.ceil(n / 4096) * 4096;
  const kb = (n) => Math.ceil(n / 1024);
  const added = [];                             // (what this call wrote: deleted again if a later one fails)
  try {
    const { hello } = found;
    for (const x of [mod, ...packs])
      if (hello.abi !== x.info.abi) throw fail("abi", `fm1-dock speaks ABI ${hello.abi}, ${x.info.name} ${x.info.abi}`);
    if (mod.info.fx && !hello.fx) throw fail("nofx", "");
    const list = await found.dock.modules();
    const old = list.find((m) => m.name === mod.info.name), there = !!old;
    const need = packs.filter((p) => { const o = list.find((m) => m.name === p.info.name); return !o || o.version < p.info.version; });
    // (the synth there as it is, a pack of it not: only the pack goes)
    const only = there && need.length > 0 && old.version === mod.info.version;
    // (an update of the synth or of a pack takes the old one's place: only new ones need room)
    const fresh = [...(there ? [] : [mod]), ...need.filter((p) => !list.some((m) => m.name === p.info.name))];
    const total = fresh.reduce((a, x) => a + sec(x.blob.length), 0);
    const big = fresh.reduce((a, x) => Math.max(a, sec(x.blob.length)), 0);
    const pks = `data pack${need.length > 1 ? "s" : ""} ${need.map((p) => p.info.name).join(", ")}`;
    const what = only ? `${mod.info.name}'s ${pks}` : need.length ? `${mod.info.name} and its ${pks}` : mod.info.name;
    if (total > hello.free || big > hello.largest)
      throw fail("space", `${what} need${need.length && !only ? "" : "s"} ${kb(total)} KB${fresh.length > 1 ? ` (the biggest piece ${kb(big)} KB)` : ""}, fm1-dock has ${Math.floor(hello.free / 1024)} KB free, the largest piece ${Math.floor(hello.largest / 1024)} KB.`);
    const upd = there && !only;
    if (!await ask(`${upd ? "Update" : "Add"} ${what} ${upd ? "in" : "to"} the fm1-dock on the FM-1?`)) return null;
    const order = [...(only ? [] : [mod]), ...need].sort((a, b) => b.blob.length - a.blob.length);
    const sum = order.reduce((a, x) => a + x.blob.length, 0);
    let done = 0;
    for (const x of order) {
      if (!found) {                             // (it restarted to run the last one: found again)
        found = await findDock(midi);
        if (!found) throw fail("nodock", "");
      }
      const label = x === mod ? x.info.name : `${x.info.name} (its data pack)`;
      const r = await found.dock.deploy(x.blob, (f, t) => progress((done + f * x.blob.length) / sum, `${label}, ${t}`));
      if (!(x === mod ? there : list.some((m) => m.name === x.info.name))) added.push(x.info.name);
      done += x.blob.length;
      if (r.restarting) {                       // (its USB goes away for a moment: not asked before it is back)
        progress(done / sum, "the device restarts to run it…");
        found.dock.close();
        found = null;
        await sleep(4000);
      }
    }
    return mod.info.name;
  } catch (e) {
    if (added.length) {                         // a part of it went in: taken out again, so nothing is half added
      let undone = false;
      try {
        if (!found) found = await findDock(midi);
        if (found) {
          for (const n of added.reverse()) await found.dock.command(CMD.DELETE, n);
          undone = true;
        }
      } catch (_) { /* (said below) */ }
      throw fail("half", `${added.join(" and ")} went in, the rest did not (${e.message || explain(e)}). `
        + (undone ? `${added.join(" and ")} ${added.length > 1 ? "were" : "was"} deleted again: nothing changed.` : "Remove it on its card, then add it again."));
    }
    throw e;
  } finally { if (found) found.dock.close(); }
}

// a module out of the fm1-dock on the FM-1 (ask(text) confirms it first): DELETE, as the console's Delete; its flash is
// free again, its banks stay. packs: the names of data packs to delete after it (the caller leaves out those another
// synth on the unit uses); those not added on the unit are skipped. -> "done" (or the status fm1-dock gave), or null
// when cancelled
export async function removeModule(midi, name, ask, packs = []) {
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock } = found;
  try {
    const list = await dock.modules();
    const m = list.find((x) => x.name === name);
    if (!m || !isAdded(m)) throw fail("notadded", name);
    const pk = packs.filter((p) => list.some((x) => x.name === p && x.kind === "pack"));
    const what = pk.length ? `${name} and its data pack${pk.length > 1 ? "s" : ""} ${pk.join(", ")}` : name;
    if (!await ask(`Remove ${what} from the fm1-dock on the FM-1? ${pk.length ? "Their" : "Its"} flash is freed; its presets in the banks stay.`)) return null;
    const st = await dock.command(CMD.DELETE, name);
    if (st !== "done") return st;
    if (m.kind === "bluetooth" || m.kind === "big screen" || m.kind === "play")   // (the unit restarts without it: D_DELETE)
      await new Promise((r) => setTimeout(r, 3500));
    for (const p of pk) {
      const s = await dock.command(CMD.DELETE, p);
      if (s !== "done") return `${name} is removed, its data pack ${p} not: ${s}`;
    }
    return "done";
  } finally { dock.close(); }
}

// ---- presets: the synths' banks on the fm1-dock (dock.js banks), into a .hbk file and back

// the presets of the fm1-dock on midi as a .hbk's bytes: every synth's (a backup), or the synth `name`'s.
// -> { bytes, banks, names, left: banks of synths that are not on the unit (not in the file) }
export async function backupPresets(midi, name = null) {
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock } = found;
  try {
    const got = await dock.banks();
    if (!got) throw fail("nobanks", "");
    const ver = new Map((await dock.modules()).map((m) => [m.name, m.version]));
    const mine = got.banks.filter((b) => b.name && (!name || b.name === name));
    if (!mine.length) throw fail("nopresets", "");
    const entries = [];
    for (const b of mine) entries.push({ name: b.name, idx: b.idx, version: ver.get(b.name) || 0, data: await dock.bankRead(b) });
    return { bytes: hbkPack(entries), banks: mine.length, names: [...new Set(mine.map((b) => b.name))],
      left: name ? 0 : got.banks.length - mine.length };
  } finally { dock.close(); }
}

// a .hbk's presets onto the fm1-dock on midi (ask(text) confirms it first): each synth in the file gets the file's
// banks in place of all of its own; a synth that plays is started again by fm1-dock and loads them. Synths of the
// file that are not on the unit are left out. -> { banks, names, missing }, or null when cancelled
export async function restorePresets(midi, bytes, ask) {
  let entries;
  try { entries = hbkUnpack(bytes); } catch (e) { throw fail("badhbk", `${e.message}.`); }
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock } = found;
  try {
    const got = await dock.banks();
    if (!got) throw fail("nobanks", "");
    const here = new Set((await dock.modules()).map((m) => m.name));
    const todo = entries.filter((e) => here.has(e.name));
    const names = [...new Set(todo.map((e) => e.name))];
    const missing = [...new Set(entries.filter((e) => !here.has(e.name)).map((e) => e.name))];
    if (!todo.length) throw fail("nosynth", `${missing.join(", ")}.`);
    if (!await ask(`Replace the presets of ${names.join(", ")} on the device with the file's? The ones on the device now are overwritten.`))
      return null;
    for (const e of todo) {
      const st = await dock.bankWrite(e.name, e.idx, e.data);
      if (st !== "done") throw fail("bank", `${e.name}: ${st === "no space" ? "no bank free (delete another synth's presets first)" : st}.`);
    }
    const kept = new Set(todo.map((e) => `${e.name}/${e.idx}`));    // (a bank of theirs the file does not have: gone too)
    for (const b of (await dock.banks()).banks)
      if (b.name && names.includes(b.name) && !kept.has(`${b.name}/${b.idx}`)) await dock.bankErase(b);
    return { banks: todo.length, names, missing };
  } finally { dock.close(); }
}

// the synth `name`'s presets off the fm1-dock on midi (name null: the banks of synths that are not on the unit),
// ask(text) confirming first. -> the banks given back, or null when cancelled
export async function deletePresets(midi, name, ask) {
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock } = found;
  try {
    const got = await dock.banks();
    if (!got) throw fail("nobanks", "");
    const mine = got.banks.filter((b) => (name ? b.name === name : !b.name));
    if (!mine.length) throw fail("nopresets", "");
    if (!await ask(name ? `Delete ${name}'s presets from the device? This cannot be undone: export them first if you want them.`
      : "Delete the presets of synths that are no longer on the device? This cannot be undone.")) return null;
    for (const b of mine) {
      const st = await dock.bankErase(b);
      if (st !== "done") throw fail("bank", `${st}.`);
    }
    return mine.length;
  } finally { dock.close(); }
}

const BOOT_LINE = /fm1-dock (\S+) boot/g;     // dock.c's first log line at every start: "<ms> fm1-dock 0.6 boot, reset ..."

// what is on the device on midi, without changing anything: its identity (the updater's handshake: "FM-1_921", an
// SMK-37's, "ota-..." in update mode), and when it runs fm1-dock its HELLO, its modules and its version (from the
// INFO, else the log's last boot line, while the 2 KiB log still has it; opts.log false: not read), and INFO's record
// (null from an fm1-dock before it). -> { identity, model, board: "fm1" | "smk37" | null, ota, dock: { hello, modules,
// version, info, banks (dock.js banks(); null from an fm1-dock before the bank commands) } | null }; identity null: no FM-1 answered. Throws inuse when
// none answered and a port would not open (another program or tab has it)
export async function inspectDevice(midi, opts = {}) {
  const up = new Updater(midi);
  const dev = await up.find(null, { wide: true });     // (a press of Connect: ports of other names asked too)
  if (dev) dev.link.close();
  const model = dev ? dev.id.model.replace(/^ota-/i, "") : null;
  const out = { identity: dev ? dev.id.text : null, model, board: model ? (SMK_FAMILY.test(model) ? "smk37" : "fm1") : null,
    ota: !!dev && IS_OTA(dev.id), dock: null };
  if (out.ota) return out;
  if (!dev && up.busy.size) throw up.missing("FM-1 not found");   // (its port is another program's: HELLO would not get through)
  const found = await findDock(midi, dev ? { input: dev.link.input, output: dev.link.output } : null);
  if (!found) return out;
  const { dock, hello } = found;
  try {
    const modules = await dock.modules();
    const info = await dock.info();
    let version = info ? info.version : null;
    if (!info && opts.log !== false) try {
      const boots = [...(await dock.log()).text.matchAll(BOOT_LINE)];
      if (boots.length) version = boots.at(-1)[1];
    } catch (_) { /* an older fm1-dock, or the log is busy: no version */ }
    out.dock = { hello, modules, version, info, banks: await dock.banks() };
  } finally { dock.close(); }
  return out;
}

// ------------------------------------------------------------------ a tune to FM-1 SID ---

const HVSC = "https://www.hvsc.c64.org/download/C64Music/";   // fetched when played, none kept here
const SID = "FM-1 SID";
const REFUSED = ["", "a bad frame", "the GoatTracker editor is open on the FM-1: leave it (SEQ) and press again",
  "not a tune FM-1 SID plays", "a frame out of order"];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const u32le = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];

// the MODULE payloads that send a .sid (fm1-sid's web/fm1link.js tuneSteps, tools/dock.py send): B [size][song],
// D [at][bytes] in order, E; song 0 is the tune's own start song
export function tuneSteps(bytes, song = 0) {
  const steps = [Uint8Array.from([0x42, ...u32le(bytes.length), ...u32le(song)])];
  for (let at = 0; at < bytes.length; at += 256) steps.push(Uint8Array.from([0x44, ...u32le(at), ...bytes.subarray(at, at + 256)]));
  steps.push(Uint8Array.of(0x45));
  return steps;
}

export async function fetchTune(path) {
  const r = await fetch(HVSC + path);
  if (!r.ok) throw fail("hvsc", `${path}: HTTP ${r.status}`);
  const b = new Uint8Array(await r.arrayBuffer());
  const kind = String.fromCharCode(...b.subarray(0, 4));
  if (kind !== "PSID" && kind !== "RSID") throw fail("hvsc", `${path} is not a .sid`);
  return b;
}

// a tune to FM-1 SID in the fm1-dock on the FM-1: switched to FM-1 SID first when another synth plays, then the tune
// into its C64's memory, played at once; nothing goes to flash. -> "switched" or "playing"
export async function playTune(midi, bytes, song, progress = () => {}) {
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock, hello } = found;
  try {
    const sid = (await dock.modules()).find((m) => m.name === SID);
    if (!sid) throw fail("nosid", "");
    let switched = false;
    if (hello.cur !== sid.index) {
      const st = await dock.command(CMD.SELECT, SID);
      if (st !== "done") throw fail("select", st);
      switched = true;
      await sleep(2500);                        // FM-1 SID starts (its banks, the house tune)
    }
    const steps = tuneSteps(bytes, song);
    for (let i = 0; i < steps.length; i++) {
      const d = await dock.ask(CMD.MODULE, steps[i], { timeout: 1500, tries: 3 });
      if (d[0] === 11) throw fail("refused", REFUSED[d[1]] || `FM-1 SID's error ${d[1]}`);
      if (d[0] === 9) throw fail("nosid", "");
      if (d[0]) throw fail("refused", `status ${d[0]}`);
      progress((i + 1) / steps.length);
    }
    return switched ? "switched" : "playing";
  } finally { dock.close(); }
}

// ---- a synth's own file (the catalog's "imports": DX7 voices into FM6, Prophet-5/10 programs into PROPHET): in MODULE
// frames, as tools/dock.py send. The synth reads it, plays its first sound and keeps it in its banks.

const IMPORT_ERR = { 1: "it did not understand the request", 2: "there is no sound of its kind in the file", 3: "the file is too big for it",
  4: "the file arrived damaged: try again",
  5: "it has no room for more: send a whole bank, which replaces what is there" };
const IMPORT_MAX = 65536;                       // (more than any synth's buffer)
// the module `name`'s dock file takes the file (switched to it first when another synth plays); ask(text) confirms, since
// what was imported before may be replaced. -> "kept", "notkept" (it plays, but is gone at power-off), or null: cancelled
export async function importFile(midi, name, bytes, ask, progress = () => {}, warn = "") {
  if (bytes.length > IMPORT_MAX) throw fail("import", "the file is too big for it.");
  if (!bytes.length) throw fail("import", "the file is empty.");
  if (bytes[0] !== 0xf0) throw fail("import", "that is not a SysEx file (.syx).");
  const found = await findDock(midi);
  if (!found) throw fail("nodock", "");
  const { dock, hello } = found;
  try {
    const m = (await dock.modules()).find((x) => x.name === name);
    if (!m) throw fail("notadded", name);
    if (!await ask(`Send this file to ${name} on the device? ${warn}`.trim())) return null;
    if (hello.cur !== m.index) {
      const st = await dock.command(CMD.SELECT, name);
      if (st !== "done") throw fail("import", `fm1-dock did not switch to ${name}: ${st}.`);
      await sleep(2000);                        // (it starts)
      if ((await dock.hello()).cur !== m.index) throw fail("import", `${name} did not start on the device.`);
    }
    const logAt = (await dock.hello()).logW;
    const steps = tuneSteps(bytes);
    for (let i = 0; i < steps.length; i++) {
      const end = i === steps.length - 1;       // the end: read and written to flash; asked once (again: the voices twice)
      let d;
      try { d = await dock.ask(CMD.MODULE, steps[i], end ? { timeout: 10000, tries: 1 } : { timeout: 1500, tries: 3 }); } catch (e) {
        throw end ? fail("import", `${name} got the file, but did not answer: look on the device before you send it again.`) : e;
      }
      if (end && d[0] === 11 && d[1] === 6) return "notkept";
      if (d[0] === 11) throw fail("import", `${name} did not take it: ${IMPORT_ERR[d[1]] || `its error ${d[1]}`}.`);
      if (d[0] === 9) throw fail("import", `${name} is not playing, or this version of it takes no files.`);
      if (d[0]) throw fail("import", `${name} did not take it (status ${d[0]}).`);
      progress((i + 1) / steps.length);
    }
    // (FM6 and PROPHET before version 3 answer "done" whether it was kept or not: their log line tells)
    let said = "";
    try { said = (await dock.log(logAt)).text; } catch (_) { throw fail("import", `${name} took the file, but whether it is kept is not known: look on the device before you send it again.`); }
    return /not kept|no flash bank/i.test(said) ? "notkept" : "kept";
  } finally { dock.close(); }
}

const HELP = "fm1-dock's page has a list of what to try, joakimeriksson.github.io/fm1-dock/#help";
const SAY = {
  import: "Not imported: ",
  nomidi: "This browser has no Web MIDI, so it cannot reach the FM-1: open the page in Chrome or Edge on a computer, or Chrome on Android (not on an iPhone or iPad: no browser there has it).",
  denied: "MIDI (SysEx) was not allowed. Allow MIDI in the site settings (the icon at the left of the address bar), reload the page and press again.",
  notfound: "FM-1 not found. Plug it in with a USB data cable (a charge-only cable powers it but carries no data), switch it on, close other programs and tabs that use MIDI, and press again. Still nothing: " + HELP + ".",
  inuse: "The FM-1 is there, but another program or browser tab is using its MIDI port, and Windows lets only one at a time have it. Close the Firmware Hub's tab, a DAW, M-VAVE's app or any other MIDI program, then press again. Ports that would not open: ",
  model: "The connected device is not the one this package is for: nothing was written.",
  nosmk: "There is no SMK-37 package of this firmware on this site: it runs on the FM-1 only.",
  foreign: "The FM-1 is in the update mode of another firmware: finish that update with its own installer, then press Install again.",
  stopped: "Stopped. Replug the USB cable and press Install again: the FM-1 stays in update mode until it is finished.",
  lost: "The USB connection was lost. Replug it and press Install again: the FM-1 stays in update mode until it is finished.",
  noloader: "The FM-1 in update mode was not found. Replug the USB cable and press Install again (it stays in update mode until it is finished).",
  noreturn: "The FM-1 did not come back. Switch it off and on.",
  mismatch: "Written, but the FM-1 reports another firmware: ",
  badpkg: "The package on this page failed its check, nothing was written. Reload the page. ",
  badreq: "The FM-1 asked for something outside the package; nothing more was sent. ",
  addonsota: "The FM-1 is in update mode, and synths you added sit where this package goes: nothing was written. Finish the install with the package you started it with (it keeps them), then remove those synths before you install this one.",
  addons: "Some of your add-ons sit where this firmware goes, and fm1-dock never installs over an add-on: nothing was written. Remove them first, then install again. In the way: ",
  addonsnodock: "fm1-dock refused it: add-ons sit where it goes, and nothing was written. The page cannot remove them now, because fm1-dock did not answer it (in the USB rescue, OCT− held at power-on, it never does). Switch the FM-1 off, then on without holding a key (or with OCT+ held: the safe start, the sine only), and press Install again: the page then offers to remove them.",
  addonshidden: "fm1-dock refused it for an add-on where it goes, but lists none there: nothing was written. Switch the FM-1 off and on, press Connect, remove what the meter shows (a damaged add-on shows as SLOT ?) and install again. Still refused: open an issue on fm1-dock's GitHub with what the page says.",
  remove: "An add-on could not be removed, so nothing was installed: ",
  nofx: "This fm1-dock cannot take effects yet: they come with fm1-dock 0.10. Install the latest fm1-dock first.",
  nobanks: "This fm1-dock cannot back up presets yet: that comes with fm1-dock 0.10. Install the latest fm1-dock first.",
  nopresets: "No saved presets found on the device.",
  badhbk: "That file could not be used: ",
  nosynth: "None of the file's synths are on the device. Add the synth first, then restore: ",
  bank: "The presets could not be written: ",
  nodock: "No FM-1 running fm1-dock found. Install fm1-dock first (above), plug the FM-1 in with a USB data cable, close other apps that use MIDI, and press again. If it runs fm1-dock and still does not answer, switch it on with OCT+ held (the safe start) and press again.",
  notadded: "fm1-dock has no added module of that name: ",
  half: "Not added: ",
  abi: "This fm1-dock is too old or too new for the module: install the latest fm1-dock first. ",
  nosid: "FM-1 SID is not in the fm1-dock on the FM-1: add it first (Add FM-1 SID, above).",
  space: "Not enough room in fm1-dock for it: remove another added synth first (Remove on its card on fm1-dock's page, or the Console's module list). ",
  select: "fm1-dock did not switch to FM-1 SID: ",
  refused: "FM-1 SID did not take it: ",
  hvsc: "Could not fetch the tune from the High Voltage SID Collection: ",
  start: "Starting the update", verify: "The FM-1 checks the package", loader: "Switching to update mode",
  write: "Writing: do not unplug the FM-1", reboot: "Restarting",
};

const DETAIL = ["badpkg", "badreq", "abi", "space", "half", "select", "refused", "hvsc", "notadded", "addons", "badhbk", "nosynth", "bank", "import", "remove"];
// an error of the functions above in words for the page
export function explain(e) {
  if (!SAY[e.code]) return `Error: ${e.message}`;
  return SAY[e.code] + (e.code === "mismatch" || e.code === "inuse" || e.code === "notfound" ? e.detail || "" : DETAIL.includes(e.code) ? e.message : "");
}

const confirmAsk = async (q) => confirm(q);
const yes = async () => true;
const names = (a) => (a.length > 1 ? `${a.slice(0, -1).join(", ")} and ${a.at(-1)}` : a[0] || "");

// the MIDI ports this browser sees, in words for "not found": none at all is the cable, the USB port or the operating
// system; some, none of them the FM-1's, another program holding it or a firmware that does not answer
export function portsSeen(midi) {
  const seen = new Set();
  for (const ports of [midi.inputs, midi.outputs]) ports.forEach((p) => { if (p.state !== "disconnected") seen.add(p.name || "?"); });
  return seen.size ? ` This browser sees these MIDI ports, and none answered as an FM-1: ${[...seen].join(", ")}.`
    : " This browser sees no MIDI port at all: try another cable and USB port (no hub), and reload the page after plugging it in.";
}

// a button, a progress bar and a status line in el, for the firmware id (FIRMWARES); opts.buttonClass, opts.ask,
// opts.onDone(product), opts.onChange() (add-ons were removed, whatever came after). When add-ons stand in the way, a
// second button removes them (after one question) and installs.
export function installButton(el, id, opts = {}) {
  const fw = FIRMWARES[id];
  if (!fw) throw new Error(`fm1install: no firmware ${id}`);
  el.classList.add("fm1-install");
  el.innerHTML = "";
  const btn = Object.assign(document.createElement("button"), { type: "button", className: opts.buttonClass || "", disabled: true });
  btn.textContent = `Install ${fw.name} on my FM-1`;
  const bar = Object.assign(document.createElement("progress"), { max: 100, value: 0, hidden: true });
  const status = document.createElement("p");
  status.className = "fm1-install-status";
  status.setAttribute("role", "status");
  const note = document.createElement("p");
  note.className = "fm1-install-note";
  note.textContent = "Over USB, in Chrome or Edge. Do not unplug the device while it writes. " +
    (fw.keeps ? fw.keeps + " " : "") + "Installing firmware is at your own risk; OCT− held at power-on is the USB rescue.";
  const picker = Object.assign(document.createElement("fieldset"), { className: "fm1-packs", hidden: true });
  const fix = Object.assign(document.createElement("button"), { type: "button", hidden: true,
    className: `fm1-fix${/\bbtn\b/.test(opts.buttonClass || "") ? " btn danger" : ""}` });
  el.append(picker, btn, bar, status, fix, note);
  const say = (text) => { status.textContent = text; };
  let entry = null, pkg = null, writing = false;   // (pkg: the last package loaded, by its file)
  let inWay = null;                                // the add-ons the last try found in the way (fix removes them)
  let packId = "";                                 // the package picked ("" the standard one)
  const KEY = `fm1-pack:${id}`;
  const packOf = (pid) => (fw.packs || []).find((p) => p.id === pid);
  const chosen = () => {                           // the catalogue entry of the picked package, with its own variants
    if (!packId || !entry.packs || !entry.packs[packId]) return entry;
    const p = entry.packs[packId];
    return { ...entry, file: p.file, sha256: p.sha256, size: p.size, product: p.product, variants: p.variants || {} };
  };
  const label = () => {
    const p = packOf(packId);
    return `${fw.name} ${entry.version}` + (packId && p ? ` (${p.label})` : "");
  };
  const setBtn = () => {
    const e = chosen();
    btn.textContent = `Install ${label()} on my ${e.variants && Object.keys(e.variants).length ? "FM-1 or SMK-37" : "FM-1"}`;
  };
  const showPicker = () => {
    const packs = (fw.packs || []).filter((p) => p.id === "" || (entry.packs && entry.packs[p.id]));
    if (packs.length < 2) return;
    try { const v = localStorage.getItem(KEY); if (v !== null && packs.some((p) => p.id === v)) packId = v; } catch (_) { /* none */ }
    picker.innerHTML = "";
    picker.append(Object.assign(document.createElement("legend"), { textContent: "Which package?" }));
    for (const p of packs) {
      const e = p.id ? entry.packs[p.id] : entry;
      const fm1Only = !(e.variants && Object.keys(e.variants).length);
      const row = document.createElement("label");
      row.className = "fm1-pack";
      const r = Object.assign(document.createElement("input"), { type: "radio", name: `fm1-pack-${id}`, value: p.id, checked: p.id === packId });
      r.addEventListener("change", () => {
        packId = p.id;
        try { localStorage.setItem(KEY, packId); } catch (_) { /* fine */ }
        say(""); setBtn(); inWay = null; fix.hidden = true;
      });
      const txt = document.createElement("span");
      const h = Object.assign(document.createElement("b"), { textContent: p.label });
      const has = Object.assign(document.createElement("span"), { className: "fm1-pack-has",
        textContent: p.has + (p.smk && !fm1Only ? ` (on the SMK-37: ${p.smk})` : "") + "." });
      const why = Object.assign(document.createElement("span"), { className: "fm1-pack-why", textContent: p.why });
      txt.append(h, has, why);
      row.append(r, txt);
      picker.append(row);
    }
    const more = Object.assign(document.createElement("p"), { className: "fm1-pack-more", textContent:
      "Every package is the same fm1-dock; only the synths built into it differ; from 0.10 the fewer it has, the more room " +
      "for added ones. Switch any time: the synths you added, your settings and presets stay. From 0.10 a package with " +
      "more built-in synths may need the room of some you added: the install then names them and offers to remove them first." });
    picker.append(more);
    picker.hidden = false;
  };

  if (!navigator.requestMIDIAccess) say(SAY.nomidi);
  catalog().then((c) => {
    entry = c.firmwares && c.firmwares[id];
    if (!entry) { say(`No ${fw.name} package on this site yet.`); return; }
    showPicker();
    setBtn();
    btn.disabled = !navigator.requestMIDIAccess;
    if (entry.variants && Object.keys(entry.variants).length)
      note.textContent += " An SMK-37 keyboard gets its own package (Pro, Elite, MKE-P37).";
  }).catch((e) => say(`Could not load the list of packages (${e.message}).`));

  addEventListener("beforeunload", (e) => { if (writing) { e.preventDefault(); e.returnValue = ""; } });
  // the install; removeFirst: the add-ons in the way, asked about first and removed before it
  const run = async (removeFirst) => {
    if (writing || !entry) return;
    writing = true; btn.disabled = true; fix.disabled = true; el.dataset.busy = "1";
    let removed = false;
    try {
      let midi;
      try { midi = await navigator.requestMIDIAccess({ sysex: true }); } catch (_) { throw fail("denied", ""); }
      say("Looking for the FM-1 …");
      const pick = chosen();
      let want;
      try { want = await entryFor(midi, pick); }      // (the FM-1's package, or the SMK-37 model's)
      catch (e) {
        if (e.code === "nosmk" && packId) throw new Error(`The ${packOf(packId).label} is for the FM-1 only; pick another package for the SMK-37 (and add its synths from the catalog).`);
        if (e.code === "notfound") e.detail = portsSeen(midi);
        throw e;
      }
      if (!pkg || pkg.file !== want.file) pkg = { ...await loadPackage(want), file: want.file };
      let ask = opts.ask || confirmAsk;
      if (removeFirst) {                              // (after the package passed its checks: nothing removed for nothing)
        const n = removeFirst.length, them = n > 1 ? "them" : "it";
        const q = fw.keeps
          ? `Remove ${names(removeFirst)} from the fm1-dock on the FM-1, then install ${label()}? ${n > 1 ? "Their" : "Its"} presets stay on the unit; add ${them} again from the catalog afterwards if ${n > 1 ? "they fit" : "it fits"}.`
          : `${fw.name} replaces fm1-dock and its add-ons. Remove ${names(removeFirst)} from the fm1-dock on the FM-1, then install ${label()}? Back up your presets on fm1-dock's page first if you want to keep them.`;
        if (!await ask(q)) { say("Cancelled: nothing was removed or written."); return; }
        fix.hidden = true;
        bar.hidden = false; bar.value = 0;
        removed = true;                               // (set first: a removal that fails part-way still refreshes the page)
        const left = await removeAddons(midi, removeFirst, (i, of, name) => {
          bar.value = Math.round((100 * i) / Math.max(1, of));
          if (name) say(`Removing ${name} (${i + 1} of ${of}) …`);
        });
        if (left.length) throw fail("remove", `${names(left)} ${left.length > 1 ? "are" : "is"} still on the unit.`);
        say("Removed. Starting the install …");
        bar.value = 0;
        ask = yes;                                    // (asked once, for both)
        inWay = null;
      }
      const reads = Math.ceil(pkg.image.length / 512);
      const step = (k, n) => {
        if (k === "verify") { bar.hidden = false; bar.value = Math.min(10, n / 8); }
        if (k === "write") { bar.hidden = false; bar.value = 10 + Math.min(89, (89 * n) / reads); }
        if (k === "done") { bar.value = 100; return; }
        if (SAY[k]) say(SAY[k] + (k === "write" ? ` (${Math.round(bar.value)} %)` : ""));
      };
      const got = await installOn(midi, pkg, label(), ask, step);
      if (got === null) say("Cancelled: nothing was written.");
      else { say(`Done: the FM-1 runs ${label()} (${got}).`); if (opts.onDone) opts.onDone(got); }
    } catch (e) {
      if (e.code === "addons" && e.names && e.names.length) {
        inWay = e.names;
        const n = e.names.length, list = names(e.names);
        say(fw.keeps
          ? `Not installed: ${list} ${n > 1 ? "sit" : "sits"} where ${label()} goes, and fm1-dock never installs over an add-on. Nothing was written. Remove ${n > 1 ? "them" : "it"} first with the button below (presets stay; add ${n > 1 ? "them" : "it"} again afterwards if there is room), or pick a package with fewer built-in synths.`
          : `Not installed: ${fw.name} would write over ${list}, and fm1-dock never installs over an add-on. Nothing was written. ${fw.name} replaces fm1-dock and its add-ons anyway: remove ${n > 1 ? "them" : "it"} with the button below, and it installs.`);
        fix.textContent = n > 1 ? `Remove these ${n} add-ons and install` : `Remove ${e.names[0]} and install`;
        bar.hidden = true;
        fix.hidden = false;
      } else {
        say(SAY[e.code] ? SAY[e.code] + (e.code === "mismatch" || e.code === "inuse" || e.code === "notfound" ? e.detail || "" : DETAIL.includes(e.code) ? e.message : "")
          : `Error: ${e.message}`);
        if (e.code !== "remove") { inWay = null; fix.hidden = true; }
        if (/^addons|^remove/.test(e.code || "")) bar.hidden = true;   // (nothing was written: no bar part-way)
      }
      console.error(e);
    } finally {
      writing = false; btn.disabled = false; fix.disabled = false; delete el.dataset.busy;
      if (removed && opts.onChange) opts.onChange();
    }
  };
  btn.addEventListener("click", () => run(null));
  fix.addEventListener("click", () => { if (inWay) run(inWay); });
}

// "Add FM-1 SID to my fm1-dock": a button, a progress bar and a status line in el, for the module id (index.json's
// modules); opts.buttonClass, opts.ask, opts.onDone(name)
export function addButton(el, id, opts = {}) {
  el.classList.add("fm1-install");
  el.innerHTML = "";
  const btn = Object.assign(document.createElement("button"), { type: "button", className: opts.buttonClass || "", disabled: true });
  btn.textContent = "Add it to my fm1-dock";
  const bar = Object.assign(document.createElement("progress"), { max: 100, value: 0, hidden: true });
  const status = document.createElement("p");
  status.className = "fm1-install-status";
  status.setAttribute("role", "status");
  const note = document.createElement("p");
  note.className = "fm1-install-note";
  el.append(btn, bar, status, note);
  const say = (text) => { status.textContent = text; };
  let entry = null, mod = null, busy = false;

  if (!navigator.requestMIDIAccess) say(SAY.nomidi);
  catalog().then((c) => {
    entry = c.modules && c.modules[id];
    if (!entry) { say("This module is not on this site yet."); return; }
    const title = entry.title || entry.name;
    btn.textContent = `Add ${title} ${entry.version} to my fm1-dock`;
    note.textContent = `Into fm1-dock on the FM-1, over USB in Chrome or Edge, in about half a minute: the other synths, ` +
      `the settings and the presets stay. Then hold HOME and pick ${entry.name}.` + (entry.songs ? ` It comes with ${entry.songs}.` : "");
    btn.disabled = !navigator.requestMIDIAccess;
  }).catch((e) => say(`Could not load the list of modules (${e.message}).`));

  addEventListener("beforeunload", (e) => { if (busy) { e.preventDefault(); e.returnValue = ""; } });
  btn.addEventListener("click", async () => {
    if (busy || !entry) return;
    busy = true; btn.disabled = true;
    try {
      mod ||= await loadModule(entry);
      let midi;
      try { midi = await navigator.requestMIDIAccess({ sysex: true }); } catch (_) { throw fail("denied", ""); }
      say("Looking for fm1-dock on the FM-1 …");
      const got = await addModule(midi, mod, opts.ask || confirmAsk, (x, t) => {
        bar.hidden = false; bar.value = Math.round(x * 100); say(`Sending: ${t}`);
      });
      if (got === null) say("Cancelled: nothing was sent.");
      else { bar.value = 100; say(`Done: ${got} is in fm1-dock. Hold HOME on the FM-1 and pick it.`); if (opts.onDone) opts.onDone(got); }
    } catch (e) {
      say(SAY[e.code] ? SAY[e.code] + (["badpkg", "abi", "space"].includes(e.code) ? e.message : "") : `Error: ${e.message}`);
      console.error(e);
    }
    busy = false; btn.disabled = false;
  });
}

// one button per tune ({ title, by, path, song }) in el; each fetches the tune from HVSC and plays it on FM-1 SID
export function tuneButtons(el, tunes, opts = {}) {
  el.classList.add("fm1-install", "fm1-tunes");
  el.innerHTML = "";
  const row = document.createElement("div");
  row.className = "fm1-tunes-row";
  const status = document.createElement("p");
  status.className = "fm1-install-status";
  status.setAttribute("role", "status");
  const say = (text) => { status.textContent = text; };
  const buttons = tunes.map((t) => {
    const b = Object.assign(document.createElement("button"), { type: "button", className: opts.buttonClass || "" });
    b.innerHTML = `<span class="fm1-tune-play">▶</span> ${t.title} <small>${t.by}</small>`;
    b.title = `${t.title} by ${t.by}: from the High Voltage SID Collection to FM-1 SID on your FM-1, over USB`;
    return b;
  });
  row.append(...buttons);
  el.append(row, status);
  if (!navigator.requestMIDIAccess) { say(SAY.nomidi); buttons.forEach((b) => { b.disabled = true; }); return; }
  let busy = false;
  tunes.forEach((t, i) => buttons[i].addEventListener("click", async () => {
    if (busy) return;
    busy = true; buttons.forEach((b) => { b.disabled = true; });
    try {
      say(`Fetching ${t.title} …`);
      const bytes = await fetchTune(t.path);
      let midi;
      try { midi = await navigator.requestMIDIAccess({ sysex: true }); } catch (_) { throw fail("denied", ""); }
      say(`Sending ${t.title} to the FM-1 …`);
      const how = await playTune(midi, bytes, t.song || 0, (x) => say(`Sending ${t.title}: ${Math.round(x * 100)} %`));
      say(`${how === "switched" ? "Switched the FM-1 to FM-1 SID: " : ""}${t.title} by ${t.by} is playing on your FM-1.`);
    } catch (e) {
      say(SAY[e.code] ? SAY[e.code] + (["select", "refused", "hvsc"].includes(e.code) ? e.message : "") : `Error: ${e.message}`);
      console.error(e);
    }
    busy = false; buttons.forEach((b) => { b.disabled = false; });
  }));
}
