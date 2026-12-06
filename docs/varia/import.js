// SPDX-License-Identifier: GPL-3.0-only
// VARIA's import: the player's own tone files (.svz from the ZEN-Core family, .b67 tone libraries) read in this
// browser, their virtual-analog tones as VARIA patches (svz.js / b67.js -> vapatch.js), auditioned on VARIA's engine
// (varia.wasm in an AudioWorklet), picked into a set of up to 64 and sent to VARIA over WebMIDI (dock.js) as one
// pack (vapz.js), or saved as a .vaz. Nothing is uploaded: the files stay where they are, and what is sent goes
// only to the device the player picks.
//
// Mounts into <div id="import-app"> (data-links="off" leaves out the links to free tone collections), or call
// mount(element).
import { CMD, STATUS, Dock, name24 } from "../dock.js";
import { readSvz } from "./svz.js";
import { readB67 } from "./b67.js";
import { pack as vapPack } from "./vapatch.js";
import * as Z from "./vapz.js";

const MODULE = "VARIA";
const SHOW = 200;                               // rows drawn at once (more on request)
const HERE = new URL(".", import.meta.url);
// VARIA's answers to a file (varia_module.c data())
const REFUSED = { 1: "a frame it does not know", 3: "not a VARIA patch or pack", 4: "a frame out of order",
  5: "its banks are full", 6: "a flash write failed", 7: "the file did not arrive whole" };
// the computer's keys as a keyboard: the lower row white, the upper black, from C
const KEYS = { a: 0, w: 1, s: 2, e: 3, d: 4, f: 5, t: 6, g: 7, y: 8, h: 9, u: 10, j: 11, k: 12, o: 13, l: 14, p: 15, ";": 16 };
const LINKS = [
  ["https://www.benis.it/cm/articoli/ZenCoreDownload.htm", "ZEN-Core tone downloads"],
  ["https://www.benis.it/cm/ZC_Editor/LIB1_FreeCollection_ENG.htm", "LIB1 free collection (.b67)"],
  ["https://www.benis.it/cm/ZC_Editor/Banks_Free.htm", "free banks"],
];

const CSS = `
.vi { --vi-gap: 12px; }
.vi .vi-drop { border: 2px dashed var(--line-2); border-radius: 12px; padding: 18px 14px; text-align: center; color: var(--muted); }
.vi .vi-drop.over { border-color: var(--acc); color: var(--fg); background: var(--acc-soft); }
.vi .vi-drop p { margin: 0 0 10px; }
.vi .vi-files { display: flex; flex-wrap: wrap; gap: 6px; margin: 10px 0 0; padding: 0; list-style: none; }
.vi .vi-files li { display: inline-flex; align-items: center; gap: 6px; }
.vi .vi-cols { display: grid; grid-template-columns: minmax(0, 1.25fr) minmax(0, 1fr); gap: 14px; margin-top: 14px; }
@media (max-width: 860px) { .vi .vi-cols { grid-template-columns: minmax(0, 1fr); } }
.vi .vi-tools { display: flex; flex-wrap: wrap; gap: 8px 12px; align-items: center; margin-bottom: 10px; }
.vi .vi-tools input[type=search] { flex: 1 1 180px; min-width: 0; padding: 7px 11px; border-radius: 10px; border: 1px solid var(--line-2);
  background: var(--surface); color: var(--fg); font: 0.92rem var(--sans); min-height: 38px; }
.vi .vi-tools label { display: inline-flex; gap: 6px; align-items: center; font-size: 0.88rem; color: var(--fg-2); cursor: pointer; }
.vi .vi-list { list-style: none; margin: 0; padding: 0; max-height: min(560px, 70vh); overflow: auto; border: 1px solid var(--line); border-radius: 10px; }
.vi .vi-set { list-style: none; margin: 0; padding: 0; max-height: min(470px, 70vh); overflow: auto; border: 1px solid var(--line); border-radius: 10px; counter-reset: none; }
.vi .vi-list li, .vi .vi-set li { display: flex; align-items: center; gap: 8px; padding: 5px 8px; border-bottom: 1px solid var(--line); min-height: 42px; }
.vi .vi-list li:last-child, .vi .vi-set li:last-child { border-bottom: 0; }
.vi .vi-list li.cur, .vi .vi-set li.cur { background: var(--acc-soft); }
.vi .vi-list li.no { opacity: 0.55; }
.vi .vi-name { font: 500 0.92rem var(--mono); white-space: pre; overflow: hidden; text-overflow: ellipsis; min-width: 0; }
.vi .vi-src { color: var(--muted); font-size: 0.75rem; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.vi .vi-main { flex: 1 1 auto; min-width: 0; display: flex; flex-direction: column; line-height: 1.25; }
.vi .vi-badges { display: flex; flex-wrap: wrap; gap: 4px; flex: none; justify-content: flex-end; max-width: 46%; }
.vi .vi-b { font: 600 0.66rem var(--mono); text-transform: uppercase; letter-spacing: 0.04em; padding: 1px 6px; border-radius: 5px;
  border: 1px solid color-mix(in srgb, var(--warn) 45%, transparent); color: var(--warn); background: color-mix(in srgb, var(--warn) 9%, transparent); white-space: nowrap; }
.vi .vi-b.off { color: var(--muted); border-color: var(--line-2); background: transparent; }
.vi .vi-slot { font: 600 0.8rem var(--mono); color: var(--acc-text); width: 2.2em; text-align: right; flex: none; }
.vi .vi-ic { min-width: 34px; min-height: 34px; padding: 0 8px; flex: none; }
.vi .vi-more { display: flex; justify-content: center; padding: 8px; }
.vi .vi-meter { height: 8px; border-radius: 4px; background: var(--surface-2); overflow: hidden; margin: 8px 0 4px; display: flex; }
.vi .vi-meter i { display: block; height: 100%; background: var(--acc); border-right: 1px solid var(--bg); }
.vi .vi-meter.bad i { background: var(--bad); }
.vi .vi-bar { height: 4px; border-radius: 2px; background: var(--surface-2); margin-top: 8px; overflow: hidden; }
.vi .vi-bar i { display: block; height: 100%; width: 0; background: var(--acc); }
.vi .vi-say { min-height: 1.4em; margin: 8px 0 0; font-size: 0.88rem; }
.vi .vi-say.bad { color: var(--bad); } .vi .vi-say.ok { color: var(--ok); }
.vi .vi-kb { display: flex; flex-wrap: wrap; gap: 8px 12px; align-items: center; margin-top: 10px; font-size: 0.85rem; color: var(--muted); }
.vi .vi-kb kbd { font: 0.75rem var(--mono); border: 1px solid var(--line-2); border-bottom-width: 2px; border-radius: 5px; padding: 0 5px; background: var(--surface); color: var(--fg-2); }
.vi .vi-lvl { width: 64px; height: 6px; border-radius: 3px; background: var(--surface-2); overflow: hidden; }
.vi .vi-lvl i { display: block; height: 100%; width: 0; background: var(--ok); transition: width 0.12s; }
.vi .vi-dev select { flex: 1 1 200px; }
.vi .vi-empty { color: var(--muted); padding: 16px; text-align: center; font-size: 0.9rem; }
.vi .vi-links { font-size: 0.85rem; color: var(--muted); margin: 10px 0 0; }
.vi .vi-links a { white-space: nowrap; }
`;

const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
const kb = (n) => `${(n / 1024).toFixed(1)} KB`;

export function mount(root) {
  if (!root || root.dataset.mounted) return null;
  root.dataset.mounted = "1";
  if (!document.getElementById("vi-css")) {
    const st = document.createElement("style");
    st.id = "vi-css";
    st.textContent = CSS;
    document.head.append(st);
  }
  root.classList.add("vi");
  const links = root.dataset.links !== "off";
  root.innerHTML = `
  <div class="vi-drop" data-r="drop">
    <p>Drop your <b>.svz</b> or <b>.b67</b> files here, or</p>
    <button type="button" class="btn primary" data-r="pick">Pick files</button>
    <input type="file" data-r="file" accept=".svz,.b67" multiple hidden>
    <p class="dim small" style="margin:10px 0 0">They are read in this browser: nothing is uploaded. Only import tone
      files you're allowed to use: VARIA reads plain, readable tones only, and refuses protected ones (it unlocks nothing).</p>
    <ul class="vi-files" data-r="files"></ul>
  </div>
  ${links ? `<p class="vi-links">Free tone collections to try: ${LINKS.map(([h, t]) => `<a href="${h}" target="_blank" rel="noopener">${t}</a>`).join(" · ")} (benis.it)</p>` : ""}
  <div class="vi-cols">
    <div class="box">
      <div class="box-h"><h3>Tones</h3><span class="pill" data-r="count">no file yet</span></div>
      <div class="vi-tools">
        <input type="search" data-r="q" placeholder="Search names" aria-label="Search the tones by name">
        <label><input type="checkbox" data-r="va" checked> VA-playable only</label>
      </div>
      <ul class="vi-list" data-r="list" aria-label="Tones"><li class="vi-empty">Pick a file to see its tones.</li></ul>
      <div class="vi-kb">
        <button type="button" class="btn small" data-r="c4" disabled>▶ C4</button>
        <span>Keys <kbd>A</kbd>–<kbd>K</kbd> play (<kbd>W</kbd> <kbd>E</kbd> <kbd>T</kbd> <kbd>Y</kbd> <kbd>U</kbd> the black keys), <kbd>Z</kbd> <kbd>X</kbd> octave: <b data-r="oct">C4</b></span>
        <span class="vi-lvl" title="the engine's output"><i data-r="lvl"></i></span>
      </div>
      <p class="dim small" data-r="now" style="margin:6px 0 0">Nothing auditioned yet.</p>
    </div>
    <div class="box">
      <div class="box-h"><h3>Your set</h3><span class="pill" data-r="setcount">0 / 64</span></div>
      <p>Numbered as VARIA shows them, after its own nine (OWN 1–9). A set replaces every patch sent or saved
        on the unit before.</p>
      <ol class="vi-set" data-r="set" aria-label="The set"><li class="vi-empty">Add tones with +.</li></ol>
      <div class="vi-meter" data-r="meter" title="VARIA's nine banks"></div>
      <p class="dim small" data-r="size" style="margin:0">Empty.</p>
      <div class="row" style="margin-top:10px">
        <button type="button" class="btn small" data-r="addall" disabled>+ Add all shown</button>
        <button type="button" class="btn small danger" data-r="clear" disabled>Clear</button>
        <button type="button" class="btn small" data-r="dl" disabled>Download .vaz</button>
      </div>
      <div class="vi-dev" style="margin-top:14px; border-top:1px solid var(--line); padding-top:12px">
        <h3 style="margin:0 0 6px; font-size:1rem">Send to VARIA</h3>
        <p class="notice" data-r="nomidi" hidden>This browser has no Web MIDI: open the page in Chrome or Edge on a computer, or Chrome on Android, to send. Download .vaz works everywhere.</p>
        <div class="row">
          <button type="button" class="btn small" data-r="ports">MIDI ports</button>
          <select data-r="port" aria-label="The MIDI port of the unit running fm1-dock"><option value="">— press MIDI ports, then pick —</option></select>
          <button type="button" class="btn small" data-r="connect" disabled>Connect</button>
        </div>
        <p class="dim small" data-r="dev" style="margin:8px 0 0"></p>
        <div class="row" style="margin-top:8px">
          <button type="button" class="btn small" data-r="switch" hidden>Switch to VARIA</button>
          <button type="button" class="btn primary" data-r="send" disabled>Send to VARIA</button>
        </div>
        <div class="vi-bar"><i data-r="bar"></i></div>
        <p class="vi-say" data-r="say" role="status"></p>
      </div>
    </div>
  </div>`;
  const $ = (r) => root.querySelector(`[data-r="${r}"]`);

  // ------------------------------------------------------------------ files and tones ---
  const files = [];                             // { id, name, tones: [tone] }
  const set = [];                               // { tone }
  let shown = [], limit = SHOW, cur = null, fileId = 0;

  const vapOf = (t) => {
    if (!t.vap) { const r = vapPack(t.view); t.vap = r.bytes; t.dropped = r.dropped; t.rec = Z.record(r.bytes).length; }
    return t;
  };

  async function addFiles(list) {
    const said = [];
    for (const f of list) {
      try {
        const bytes = new Uint8Array(await f.arrayBuffer());
        const isSvz = bytes[0] === 0x53 && bytes[1] === 0x56 && bytes[2] === 0x5a, isB67 = bytes[0] === 0xf0;
        if (!isSvz && !isB67) throw new Error("not a .svz or .b67 file");
        const { tones } = isSvz ? readSvz(bytes) : readB67(bytes);
        const id = ++fileId;
        tones.forEach((t) => { t.file = f.name; t.fid = id; t.key = `${id}:${t.index}`; });
        files.push({ id, name: f.name, tones });
        const va = tones.filter((t) => t.view.playable).length;
        said.push(`${f.name}: ${tones.length} tones, ${va} VA-playable`);
      } catch (e) { said.push(`${f.name}: ${e.message}`); }
    }
    say(said.join(" · "));
    showFiles();
    filter();
  }

  function showFiles() {
    $("files").innerHTML = files.map((f) => `<li class="pill acc">${esc(f.name)} <span class="dim">${f.tones.length}</span>
      <button type="button" class="btn small vi-ic" data-x="${f.id}" aria-label="Remove ${esc(f.name)}" title="Remove">×</button></li>`).join("");
  }

  function filter() {
    const q = $("q").value.trim().toLowerCase(), va = $("va").checked;
    shown = [];
    for (const f of files) for (const t of f.tones) if ((!va || t.view.playable) && (!q || t.name.toLowerCase().includes(q))) shown.push(t);
    limit = SHOW;
    const all = files.reduce((n, f) => n + f.tones.length, 0);
    $("count").textContent = files.length ? `${shown.length} of ${all}` : "no file yet";
    $("addall").disabled = !shown.some((t) => t.view.playable);
    drawList();
  }

  function badges(t) {
    const v = t.view, out = [];
    if (!v.playable) return `<span class="vi-b off" title="No partial VARIA plays: the tone plays samples">PCM only</span>`;
    vapOf(t);
    if (v.pcm) out.push(`<span class="vi-b" title="${v.pcm} partial${v.pcm > 1 ? "s" : ""} playing samples: left out">PCM ×${v.pcm}</span>`);
    if (v.mfx) out.push(`<span class="vi-b off" title="The tone's effect (MFX) is left out">no FX</span>`);
    if (t.dropped.length) out.push(`<span class="vi-b" title="Not modelled by VARIA: ${esc(t.dropped.join(", "))}">${t.dropped.length} mod${t.dropped.length > 1 ? "s" : ""}</span>`);
    return out.join("");
  }

  function drawList() {
    if (!files.length) { $("list").innerHTML = `<li class="vi-empty">Pick a file to see its tones.</li>`; return; }
    if (!shown.length) { $("list").innerHTML = `<li class="vi-empty">No tone matches.</li>`; return; }
    const rows = shown.slice(0, limit).map((t, i) => {
      const ok = t.view.playable;
      return `<li data-i="${i}" class="${ok ? "" : "no"}${cur === t ? " cur" : ""}">
        <button type="button" class="btn small vi-ic" data-a="play" ${ok ? "" : "disabled"} aria-label="Play ${esc(t.name)}" title="Play C4">▶</button>
        <span class="vi-main"><span class="vi-name">${esc(t.name || "(no name)")}</span><span class="vi-src">${esc(t.file)} · ${t.index + 1}</span></span>
        <span class="vi-badges">${badges(t)}</span>
        <button type="button" class="btn small vi-ic" data-a="add" ${ok ? "" : "disabled"} aria-label="Add ${esc(t.name)} to the set" title="Add to the set">+</button></li>`;
    });
    if (shown.length > limit) rows.push(`<li class="vi-more"><button type="button" class="btn small" data-a="more">Show ${Math.min(SHOW, shown.length - limit)} more (${shown.length - limit} left)</button></li>`);
    $("list").innerHTML = rows.join("");
  }

  // ------------------------------------------------------------------ the set ---
  function drawSet() {
    $("setcount").textContent = `${set.length} / ${Z.USER_MAX}`;
    $("clear").disabled = !set.length;
    if (!set.length) {
      $("set").innerHTML = `<li class="vi-empty">Add tones with +.</li>`;
    } else {
      $("set").innerHTML = set.map((s, i) => `<li data-s="${i}" class="${cur === s.tone ? "cur" : ""}">
        <span class="vi-slot" title="VARIA's number (program change ${i + 9})">${i + 1}</span>
        <button type="button" class="btn small vi-ic" data-a="play" aria-label="Play ${esc(s.tone.name)}" title="Play C4">▶</button>
        <span class="vi-main"><span class="vi-name">${esc(s.tone.name)}</span><span class="vi-src">${esc(s.tone.file)} · ${s.tone.index + 1} · ${s.tone.rec} B</span></span>
        <button type="button" class="btn small vi-ic" data-a="up" ${i ? "" : "disabled"} aria-label="Move up" title="Move up">↑</button>
        <button type="button" class="btn small vi-ic" data-a="down" ${i < set.length - 1 ? "" : "disabled"} aria-label="Move down" title="Move down">↓</button>
        <button type="button" class="btn small vi-ic danger" data-a="del" aria-label="Remove ${esc(s.tone.name)}" title="Remove">×</button></li>`).join("");
    }
    const fit = Z.bankFit(set.map((s) => s.tone.rec));
    const meter = $("meter");
    meter.classList.toggle("bad", !fit.fits);
    meter.innerHTML = fit.banks.map((b) => `<i style="width:${(100 * b / fit.capacity).toFixed(2)}%" title="a bank: ${b} B"></i>`).join("");
    $("size").textContent = !set.length ? "Empty." : fit.fits
      ? `${kb(fit.used)} of ${kb(fit.capacity)}: ${fit.banks.length} of VARIA's ${Z.NBANK} banks.`
      : `Too big for VARIA's ${Z.NBANK} banks: patch ${fit.firstOut + 1} on does not fit. Take some out.`;
    $("size").className = `small ${fit.fits ? "dim" : "vi-say bad"}`;
    $("dl").disabled = !set.length || !fit.fits;
    updateSend();
  }

  function addToSet(tones) {
    let n = 0;
    for (const t of tones) {
      if (set.length >= Z.USER_MAX) break;
      if (!t.view.playable) continue;
      set.push({ tone: vapOf(t) });
      n++;
    }
    if (n < tones.filter((t) => t.view.playable).length) say(`The set is full: VARIA holds up to ${Z.USER_MAX}.`, "bad");
    drawSet();
  }

  const packBytes = () => Z.pack(set.map((s) => s.tone.vap));

  // ------------------------------------------------------------------ audition ---
  let ac = null, node = null, ready = null, octave = 0;
  const held = new Map();
  async function audio() {
    if (ready) return ready;
    ready = (async () => {
      const AC = window.AudioContext || window.webkitAudioContext;
      if (!AC || !AC.prototype || !("audioWorklet" in AC.prototype)) throw new Error("this browser cannot play the engine (no AudioWorklet)");
      ac = new AC({ latencyHint: "interactive" });
      await ac.audioWorklet.addModule(new URL("varia-worklet.js", HERE));
      node = new AudioWorkletNode(ac, "varia", { numberOfInputs: 0, outputChannelCount: [2] });
      node.connect(ac.destination);
      const wasm = await (await fetch(new URL("varia.wasm", HERE))).arrayBuffer();
      await new Promise((resolve) => {
        node.port.onmessage = (e) => {
          const m = e.data;
          if (m.type === "ready") resolve();
          else if (m.type === "level") {
            $("lvl").style.width = `${Math.min(100, Math.round(100 * Math.sqrt(m.peak)))}%`;
            root.dataset.frames = String(Number(root.dataset.frames || 0) + m.frames);
            clearTimeout(audio.t);
            audio.t = setTimeout(() => { $("lvl").style.width = "0"; }, 300);
          }
        };
        node.port.postMessage({ type: "wasm", bytes: wasm }, [wasm]);
      });
    })();
    ready.catch(() => { ready = null; });
    return ready;
  }

  async function choose(t) {
    vapOf(t);
    cur = t;
    try {
      await audio();
      if (ac.state === "suspended") await ac.resume();
    } catch (e) { say(`Audition: ${e.message}`, "bad"); return false; }
    node.port.postMessage({ type: "vap", bytes: t.vap.slice() });
    $("c4").disabled = false;
    $("now").innerHTML = `Playing <b class="mono">${esc(t.name)}</b>` + (t.dropped.length || t.view.pcm || t.view.mfx
      ? ` <span class="dim">(as VARIA plays it: ${[t.view.pcm ? "sample partials left out" : "", t.view.mfx ? "no effect" : "",
        t.dropped.length ? `not modelled: ${esc(t.dropped.join(", "))}` : ""].filter(Boolean).join("; ")})</span>` : "");
    root.querySelectorAll("li.cur").forEach((li) => li.classList.remove("cur"));
    return true;
  }
  function note(n, on) {
    if (!node) return;
    node.port.postMessage(on ? { type: "noteOn", note: n, velocity: 100 } : { type: "noteOff", note: n });
  }
  async function playC4(t) {
    if (t && t !== cur && !(await choose(t))) return;
    if (!cur || !node) return;
    note(60, true);
    setTimeout(() => note(60, false), 1100);
    drawList(); drawSet();
  }
  const typing = (e) => e.target.closest && e.target.closest("input, select, textarea, [contenteditable]");
  const visible = () => root.offsetParent !== null || getComputedStyle(root).position === "fixed";
  window.addEventListener("keydown", (e) => {
    if (e.metaKey || e.ctrlKey || e.altKey || typing(e) || !visible()) return;
    const k = e.key.toLowerCase();
    if (k === "z" || k === "x") { octave = Math.max(-3, Math.min(3, octave + (k === "z" ? -1 : 1))); $("oct").textContent = `C${4 + octave}`; e.preventDefault(); return; }
    if (!(k in KEYS) || !cur) return;
    e.preventDefault();
    if (e.repeat || held.has(k)) return;
    const n = 60 + 12 * octave + KEYS[k];
    held.set(k, n);
    if (ac && ac.state === "suspended") ac.resume();
    note(n, true);
  });
  window.addEventListener("keyup", (e) => { const k = e.key.toLowerCase(); if (held.has(k)) { note(held.get(k), false); held.delete(k); } });
  window.addEventListener("blur", () => { for (const n of held.values()) note(n, false); held.clear(); });

  // ------------------------------------------------------------------ to the unit ---
  let access = null, dock = null, running = null, varia = null, busy = false;
  const isReady = () => !!(dock && running && running.name === MODULE);
  function say(text, cls = "") { $("say").textContent = text; $("say").className = `vi-say ${cls}`; }
  const bar = (x) => { $("bar").style.width = `${Math.round(100 * x)}%`; };
  function updateSend() {
    const fit = Z.bankFit(set.map((s) => s.tone.rec));
    $("send").disabled = busy || !isReady() || !set.length || !fit.fits;
    $("connect").disabled = busy || !$("port").value;
    $("switch").hidden = !(dock && varia && !isReady());
    $("switch").disabled = busy;
  }
  if (!navigator.requestMIDIAccess) { $("nomidi").hidden = false; $("ports").disabled = true; }

  $("ports").onclick = async () => {
    try {
      access = access || await navigator.requestMIDIAccess({ sysex: true });
    } catch (_) { say("MIDI with SysEx was not allowed: the browser asks once; allow it for this page to send.", "bad"); return; }
    const sel = $("port"), was = sel.value, outs = [...access.outputs.values()];
    sel.innerHTML = `<option value="">— pick the unit's port —</option>` + outs.map((o) => `<option value="${esc(o.id)}">${esc(o.name)}</option>`).join("");
    if ([...sel.options].some((o) => o.value === was)) sel.value = was;
    say(outs.length ? `${outs.length} MIDI output${outs.length > 1 ? "s" : ""}: pick the FM-1's or the SMK-37's, then Connect.` : "No MIDI outputs: plug the unit in with a USB data cable and press MIDI ports again.");
    updateSend();
  };
  $("port").onchange = () => { dock?.close(); dock = null; running = varia = null; $("dev").textContent = ""; updateSend(); };

  async function connect() {
    const o = access.outputs.get($("port").value);
    if (!o) throw new Error("that port is gone: press MIDI ports again");
    const i = [...access.inputs.values()].find((x) => x.name === o.name);
    if (!i) throw new Error(`no MIDI input named "${o.name}" to hear the unit's answers`);
    dock?.close();
    dock = new Dock(i, o);
    running = varia = null;
    const h = await dock.hello(), mods = await dock.modules();
    running = mods.find((m) => m.index === h.cur) || null;
    varia = mods.find((m) => m.name === MODULE) || null;
    $("dev").innerHTML = `fm1-dock (ABI ${h.abi}), playing <b class="${isReady() ? "" : "dim"}">${esc(running ? running.name : "nothing")}</b>` +
      (varia ? "" : ` · <span style="color:var(--bad)">VARIA is not on this unit: add it first</span>`);
  }
  async function run(what, fn) {
    if (busy) return;
    busy = true; updateSend(); bar(0);
    try { say(`${what} …`); const r = await fn(); say(r || "", "ok"); } catch (e) { say(e.message, "bad"); }
    busy = false; bar(0); updateSend();
  }
  $("connect").onclick = () => run("Connecting", async () => { await connect(); return isReady() ? "Connected: VARIA is playing." : varia ? "Connected: switch to VARIA to send." : ""; });
  $("switch").onclick = () => run("Switching to VARIA", async () => {
    const d = await dock.ask(CMD.SELECT, name24(MODULE), { timeout: 10000, tries: 1 });
    if (d[0]) throw new Error(`fm1-dock did not switch: ${STATUS[d[0]] ?? d[0]}`);
    await new Promise((r) => setTimeout(r, 1500));
    await connect();
    return isReady() ? "VARIA is playing." : "";
  });
  $("send").onclick = () => run("Sending", async () => {
    if (!isReady()) throw new Error("connect to a unit playing VARIA first");
    const bytes = packBytes(), u32 = (v) => [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255];
    // a file to the module playing (hb_module.h): B [size][arg], D [at][bytes]..., E
    const steps = [Uint8Array.from([0x42, ...u32(bytes.length), 0, 0, 0, 0])];
    for (let at = 0; at < bytes.length; at += 256) steps.push(Uint8Array.from([0x44, ...u32(at), ...bytes.subarray(at, at + 256)]));
    steps.push(Uint8Array.of(0x45));
    for (let k = 0; k < steps.length; k++) {
      const last = k === steps.length - 1;
      const d = await dock.ask(CMD.MODULE, steps[k], { timeout: last ? 15000 : 3000, tries: last ? 1 : 3 });
      if (d[0] === 11) throw new Error(`VARIA did not take it: ${REFUSED[d[1]] ?? `its error ${d[1]}`}.`);
      if (d[0]) throw new Error(`fm1-dock did not pass it on (${STATUS[d[0]] ?? d[0]}): is VARIA playing?`);
      bar((k + 1) / steps.length);
    }
    return `Sent: ${set.length} patches (${kb(bytes.length)}). VARIA plays the first; SELECT turns through them.`;
  });

  // ------------------------------------------------------------------ the page's events ---
  const drop = $("drop");
  drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
  drop.addEventListener("dragleave", () => drop.classList.remove("over"));
  drop.addEventListener("drop", (e) => { e.preventDefault(); drop.classList.remove("over"); addFiles([...e.dataTransfer.files]); });
  $("pick").onclick = () => $("file").click();
  $("file").onchange = (e) => { addFiles([...e.target.files]); e.target.value = ""; };
  $("files").onclick = (e) => {
    const b = e.target.closest("[data-x]");
    if (!b) return;
    const id = Number(b.dataset.x);
    files.splice(files.findIndex((f) => f.id === id), 1);
    for (let i = set.length - 1; i >= 0; i--) if (set[i].tone.fid === id) set.splice(i, 1);
    if (cur && cur.fid === id) cur = null;
    showFiles(); filter(); drawSet();
  };
  let qt;
  $("q").oninput = () => { clearTimeout(qt); qt = setTimeout(filter, 120); };
  $("va").onchange = filter;
  $("list").onclick = (e) => {
    const b = e.target.closest("[data-a]");
    if (!b) return;
    if (b.dataset.a === "more") { limit += SHOW; drawList(); return; }
    const t = shown[Number(b.closest("li").dataset.i)];
    if (b.dataset.a === "play") playC4(t);
    else if (b.dataset.a === "add") addToSet([t]);
  };
  $("set").onclick = (e) => {
    const b = e.target.closest("[data-a]");
    if (!b) return;
    const i = Number(b.closest("li").dataset.s), a = b.dataset.a;
    if (a === "play") { playC4(set[i].tone); return; }
    if (a === "del") set.splice(i, 1);
    else if (a === "up" && i > 0) [set[i - 1], set[i]] = [set[i], set[i - 1]];
    else if (a === "down" && i < set.length - 1) [set[i + 1], set[i]] = [set[i], set[i + 1]];
    drawSet();
  };
  $("addall").onclick = () => addToSet(shown);
  $("clear").onclick = () => { set.length = 0; drawSet(); };
  $("c4").onclick = () => playC4(cur);
  $("dl").onclick = () => {
    const url = URL.createObjectURL(new Blob([packBytes()], { type: "application/octet-stream" }));
    const a = Object.assign(document.createElement("a"), { href: url, download: `varia-set-${set.length}.vaz` });
    document.body.append(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 5000);
  };
  document.addEventListener("visibilitychange", () => { if (document.hidden && node) node.port.postMessage({ type: "panic" }); });
  drawSet();
  return { addFiles, set, files };
}

const el = document.getElementById("import-app");
if (el) mount(el);
