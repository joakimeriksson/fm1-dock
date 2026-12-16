// SPDX-License-Identifier: GPL-3.0-only
// VARIA's page: install VARIA, send it the public set and load the demo songs, over WebMIDI with dock.js (the same
// protocol as the dock page's console and tools/dock.py: deploy, send, bank-put). Nothing is sent before a button is
// pressed; the port is the one the player picks, never a guess.
import { Dock, CMD, moduleInfo, hbkUnpack, sleep } from "../dock.js";
import { pairPorts, looksOurs } from "../install/ports.js";

const NAME = "VARIA";
const DOCK = "../modules/varia.dock";
const SET = "files/varia-public-56.vaz", MFX_SET = "files/varia-mfx-24.vaz";
const SONG_BANKS = [10, 11];                    // (varia_module.c TK_IDX, TK_BANKS: the song's banks)
const REFUSED = { 1: "it did not understand the request", 3: "it is not a VARIA patch file", 4: "it arrived damaged: try again",
  5: "its banks are full", 6: "it could not be kept in flash", 7: "it arrived cut short: try again" };

const $ = (id) => document.getElementById(id);
const S = { midi: null, pair: null, dock: null, hello: null, info: null, busy: false };
const kb = (n) => `${Math.round(n / 1024)} KB`;
const vparts = (v) => String(v || "").replace(/^v/, "").split(/[.+-]/).map((x) => parseInt(x, 10) || 0);
const atLeast = (v, a, b) => { const [x, y] = vparts(v); return x > a || (x === a && y >= b); };

function say(text, kind = "") {
  const m = $("va-msg");
  m.textContent = text;
  m.className = `msg ${kind}`.trim();
}
const bar = (f) => { $("va-bar").style.width = `${Math.round(Math.max(0, Math.min(1, f)) * 100)}%`; };

function render() {
  const on = !!S.dock && !S.busy;
  for (const b of document.querySelectorAll("[data-needs-dock]")) {
    b.disabled = !on;
    if (b.tagName === "LABEL") b.classList.toggle("disabled", !on);
  }
  const file = $("va-hbk-file");
  if (file) file.disabled = !on;
  $("va-connect").disabled = S.busy || !navigator.requestMIDIAccess;
  $("va-port").disabled = S.busy;
  const pill = $("va-pill");
  if (S.dock && S.hello) {
    const v = S.info && S.info.version ? `fm1-dock ${S.info.version}` : "fm1-dock";
    pill.textContent = `connected · ${v}`;
    pill.className = "pill ok";
  } else {
    pill.textContent = S.pair ? "no answer" : "not connected";
    pill.className = S.pair ? "pill bad" : "pill";
  }
}

async function run(what, fn) {
  if (S.busy) return;
  S.busy = true;
  render();
  bar(0);
  say(`${what}…`);
  try {
    const r = await fn();
    if (r) say(r, "ok"); else say("Cancelled.");
  } catch (e) {
    console.warn(e);
    say(e.message || String(e), "bad");
  } finally {
    S.busy = false;
    render();
  }
}

// ---- the port: listed for the player to pick, never chosen for them

function listPorts() {
  const sel = $("va-port");
  const pairs = pairPorts(S.midi.inputs, S.midi.outputs);
  S.pairs = pairs;
  sel.innerHTML = "";
  const head = new Option(pairs.length ? "Choose the FM-1's or SMK-37's port…" : "No MIDI ports found", "");
  head.disabled = true;
  head.selected = true;
  sel.append(head);
  pairs.forEach((p, i) => sel.append(new Option(`${p.name}${p.guess ? " (a guess: input and output apart)" : ""}${looksOurs(p) ? "" : " (not a known name)"}`, String(i))));
  sel.hidden = false;
}

async function connect() {
  if (!navigator.requestMIDIAccess) return;
  try {
    S.midi ||= await navigator.requestMIDIAccess({ sysex: true });
  } catch (_) {
    say("MIDI (SysEx) was not allowed. Allow MIDI for this site (the icon at the left of the address bar), reload and press Connect again.", "bad");
    return;
  }
  listPorts();
  if (S.pairs.length) say("Pick the port of your FM-1 or SMK-37 in the list.");
  else say("No MIDI ports found. Plug the unit in with a USB data cable, switch it on and press Connect again.", "bad");
}

function closeDock() {
  if (S.dock) S.dock.close();
  S.dock = null; S.hello = null; S.info = null;
}

async function openPair(pair) {
  closeDock();
  S.pair = pair;
  const dock = new Dock(pair.input, pair.output);
  try {
    S.hello = await dock.hello();
  } catch (e) {
    dock.close();
    throw new Error("No answer from fm1-dock on that port. Is fm1-dock installed and running, and is it the right port?");
  }
  S.dock = dock;
  S.info = await dock.info();
  return dock;
}

// the same ports again after the unit restarted (a deploy where code ran): by their ids, for up to 12 s
async function reopen() {
  const ids = [S.pair.input.id, S.pair.output.id];
  closeDock();
  for (let t = 0; t < 12; t++) {
    await sleep(1000);
    const i = S.midi.inputs.get(ids[0]), o = S.midi.outputs.get(ids[1]);
    if (!i || !o || i.state === "disconnected" || o.state === "disconnected") continue;
    try { return await openPair({ ...S.pair, input: i, output: o }); } catch (_) { /* (not back yet) */ }
  }
  throw new Error("The unit did not come back after its restart: pick its port again.");
}

async function pick() {
  const p = S.pairs && S.pairs[Number($("va-port").value)];
  if (!p) return;
  await run(`Asking ${p.name}`, async () => {
    await openPair(p);
    const v = S.info && S.info.version;
    let note = `fm1-dock${v ? ` ${v}` : ""} answered: ${kb(S.hello.free)} free, the largest piece ${kb(S.hello.largest)}.`;
    if (v && !atLeast(v, 1, 1)) note += " Before 1.1, PLAY's arpeggiator, sequencer, transpose and scale lock do not reach VARIA.";
    const mods = await S.dock.modules();
    note += mods.some((m) => m.name === NAME) ? " VARIA is on the unit." : " VARIA is not on the unit yet.";
    return note;
  });
}

async function fetchBytes(url) {
  const r = await fetch(url, { cache: "no-cache" });
  if (!r.ok) throw new Error(`${url}: HTTP ${r.status}`);
  return new Uint8Array(await r.arrayBuffer());
}

const sectors = (n) => Math.ceil(n / 4096) * 4096;

// ---- Install VARIA: the .dock deployed (BEGIN, DATA, COMMIT), as the console's Deploy and the catalog's Add

async function install() {
  await run("Installing VARIA", async () => {
    const blob = await fetchBytes(DOCK);
    const info = moduleInfo(blob);
    const h = await S.dock.hello();
    if (h.abi !== info.abi) throw new Error(`This fm1-dock speaks ABI ${h.abi}, VARIA was built for ${info.abi}: install the latest fm1-dock first.`);
    const old = (await S.dock.modules()).find((m) => m.name === info.name);
    if (!old && (sectors(blob.length) > h.free || sectors(blob.length) > h.largest))
      throw new Error(`VARIA needs ${kb(sectors(blob.length))}, fm1-dock has ${kb(h.free)} free (the largest piece ${kb(h.largest)}). Remove another added synth first.`);
    if (!confirm(`${old ? "Update" : "Add"} VARIA ${old ? "in" : "to"} the fm1-dock on the unit (${kb(blob.length)})? The other synths and the settings stay.`)) return null;
    const r = await S.dock.deploy(blob, (f, t) => { bar(f); say(`VARIA, ${t}`); });
    if (r.restarting) {
      say("The unit restarts to run it…");
      await reopen();
    }
    bar(1);
    return `VARIA is ${old ? "updated" : "added"}. Hold HOME on the unit and pick VARIA, then send the 56-patch set.`;
  });
}

// VARIA playing, switched to when another synth plays; -> its entry in the module list
async function variaPlaying() {
  const m = (await S.dock.modules()).find((x) => x.name === NAME);
  if (!m) throw new Error("VARIA is not on the unit: press Install VARIA first.");
  if ((await S.dock.hello()).cur !== m.index) {
    say("Switching the unit to VARIA…");
    const st = await S.dock.command(CMD.SELECT, NAME);
    if (st !== "done") throw new Error(`fm1-dock did not switch to VARIA: ${st}.`);
    await sleep(2000);
    if ((await S.dock.hello()).cur !== m.index) throw new Error("VARIA did not start on the unit.");
  }
  return m;
}

// ---- the public set: the .vaz to the module playing, as modules/varia/send.py (tools/dock.py send)

async function sendSet(file = SET, what = "the 56-patch set") {
  await run(`Sending ${what}`, async () => {
    const bytes = await fetchBytes(file);
    if (String.fromCharCode(...bytes.subarray(0, 4)) !== "VAZP") throw new Error("The set file is damaged: reload the page.");
    if (!confirm(`Send ${what} to VARIA? It replaces every patch in VARIA's banks (the songs and OWN 1-9 stay).`)) return null;
    await variaPlaying();
    const bad = await S.dock.sendFile(bytes, 0, bar);
    if (bad) {
      const { d } = bad;
      if (d[0] === 11) throw new Error(`VARIA did not take it: ${REFUSED[d[1]] || `its error ${d[1]}`}.`);
      if (d[0] === 9) throw new Error("VARIA is not playing, or this version of it takes no files.");
      throw new Error(`VARIA did not take it (status ${d[0]}, at ${bad.step}).`);
    }
    return "The set is in: VARIA plays its patch 1. Turn SELECT for the others.";
  });
}

// ---- a song: the .hbk's banks onto the unit, as tools/dock.py bank-put (only the song's banks: the patches stay)

async function loadSong(bytes, title) {
  await run(`Loading ${title}`, async () => {
    const entries = hbkUnpack(bytes).filter((e) => e.name === NAME);
    if (!entries.length) throw new Error("That file has no VARIA song in it.");
    const mods = await S.dock.modules();
    if (!mods.some((m) => m.name === NAME)) throw new Error("VARIA is not on the unit: press Install VARIA first.");
    const got = await S.dock.banks();
    if (!got) throw new Error("This fm1-dock cannot take presets over USB yet: install the latest fm1-dock first.");
    const patches = entries.some((e) => !SONG_BANKS.includes(e.idx));
    if (!confirm(`Load ${title} into VARIA? It replaces the song on the unit${patches ? " and, as this file has them, VARIA's patches" : ""}.`)) return null;
    for (let i = 0; i < entries.length; i++) {
      const e = entries[i];
      say(`${title}: bank ${i + 1} of ${entries.length}…`);
      const st = await S.dock.bankWrite(e.name, e.idx, e.data);
      if (st !== "done") throw new Error(`Not loaded: ${st === "no space" ? "no bank free on the unit (delete another synth's presets first)" : st}.`);
      bar((i + 1) / entries.length);
    }
    // (a song bank of an older, longer song: given back, as VARIA's own save does)
    const kept = new Set(entries.map((e) => e.idx));
    for (const b of (await S.dock.banks()).banks)
      if (b.name === NAME && SONG_BANKS.includes(b.idx) && !kept.has(b.idx)) await S.dock.bankErase(b);
    return `${title} is on the unit. On VARIA: FX until the TRACKER page, GLO for the song view, PLAY.`;
  });
}

// ---- wiring

function init() {
  if (!navigator.requestMIDIAccess) $("va-nomidi").hidden = false;
  $("va-connect").addEventListener("click", connect);
  $("va-port").addEventListener("change", pick);
  $("va-install").addEventListener("click", install);
  $("va-set").addEventListener("click", () => sendSet());
  $("va-mfxset").addEventListener("click", () => sendSet(MFX_SET, "the MFX set (24 patches, VARIA 0.2)"));
  for (const b of document.querySelectorAll("[data-song]"))
    b.addEventListener("click", async () => {
      try { await loadSong(await fetchBytes(b.dataset.song), b.dataset.title); } catch (e) { say(e.message, "bad"); }
    });
  $("va-hbk-file").addEventListener("change", async (ev) => {
    const f = ev.target.files && ev.target.files[0];
    ev.target.value = "";
    if (f) await loadSong(new Uint8Array(await f.arrayBuffer()), f.name);
  });
  render();
}

init();
