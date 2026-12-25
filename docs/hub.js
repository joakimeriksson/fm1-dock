// SPDX-License-Identifier: GPL-3.0-only
// fm1-dock's page: the device panel (connect, what runs on the device, install fm1-dock) and the module catalog
// (modules/modules.json: cards, filters, add to and remove from the fm1-dock on the device, the deploy area's meter).
// Over WebMIDI with install/fm1install.js and dock.js, the same protocols as the console and tools/dock.py.
// Nothing is sent before a button is pressed, and nothing is written before the question under it is answered.
// Try it (tryit.js): any module in the emulator further down the page, fm1-emu's, with no device at all.
// ?demo[=fm1|fresh|smk|stock|none]: a simulated device instead of WebMIDI (demo.js), for trying and testing the page.
//
// A module in modules/modules.json (the key is its id; fw/index.json's modules, from tools/site_packages.py, use it):
//   title, module (its name on the device, as in its .dock), by, author_url, original (its own page or repository),
//   hub (its id on the FM-1 Firmware Hub, for the card's link thefirmwarehub.com/#fw-<hub>),
//   links [{label, url}], license, voices, description (one or two sentences, about 200 characters at most, so the cards
//   stay even), more (optional: the rest of it, behind the card's "More"), tags [...] (the page adds "large" to an add-on
//   over 150 KiB: about half of an FM-1's 296 KiB on its own), kind (analog, digital, ambient, keys or utility: the
//   catalog's second row of filters), untested: true until the module has been played on a real FM-1 (a label on its
//   card), screenshot (media/...png), alt, accent (a colour from its screen, for the card's frame);
//   imports { label, accept, what }: a file the synth takes over USB (its data()): a button on its card when it is on the device;
//   save: how a player saves a sound in it, in the FM-1's button names (or that it cannot, and what it keeps): the
//   Presets box lists it for the synths on the device, the guide for all (read from the synth's source);
//   packaged: true for one in fm1-dock's package (no file, no button; size_kib for the card);
//   else file (the .dock next to modules.json), version, source, songs; pending: why the file is not here yet;
//   packs ["v37-wt.dock", ...]: the data packs it uses (README "Data packs"; .docks next to modules.json, never cards of
//   their own): Add sends those not on the device with it, Remove takes them out with it unless another synth on the
//   device lists them too, and the room it needs is the synth's and theirs.
import { catalog, installButton, tuneButtons, inspectDevice, addModule, removeModule, loadModule, explain,
  backupPresets, restorePresets, deletePresets, importFile, removeAddons, portsSeen } from "./install/fm1install.js";
import { moduleInfo, isAdded } from "./dock.js";
import { tryIndex, emulatorUrl, tryOutNews } from "./tryit.js";

const DEMO = new URLSearchParams(location.search).get("demo");
if (DEMO !== null) await (await import("./demo.js")).start(DEMO);

const REPO = "https://github.com/joakimeriksson/fm1-dock";
// the deploy area, as firmware/src/dock.c has it (DP_LO..DP_HI; the SMK-37's two areas)
const BOARD = {
  fm1: { name: "FM-1", area: 0xE0000 - 0x96000, note: "" },
  smk37: { name: "SMK-37", area: (0xB8000 - 0x70000) + (0xE2000 - 0xC2000), note: " in two areas, 288 + 128 KiB" },
};
const SIGNED_FROM = [0, 7];                     // releases built and attested on GitHub (zvenson/fm1-build)
const PAGE = 4096;                               // a module takes whole 4 KiB flash sectors
const LARGE = 150 * 1024, LARGE_TAG = "large";   // an add-on that needs about half of an FM-1's deploy area on its own
const KINDS = [["any", "Every kind"], ["analog", "Analog"], ["digital", "Digital & chip"], ["ambient", "Ambient & texture"],
  ["keys", "Keys & acoustic"], ["effect", "Effects"], ["bluetooth", "Bluetooth"], ["big screen", "Big Screen"], ["play", "Arp & sequencer"]];
const VIDEO = [   // the tunes in the video, as FM-1 SID played them there
  { title: "Arkanoid", by: "Martin Galway", path: "MUSICIANS/G/Galway_Martin/Arkanoid.sid" },
  { title: "Wizball", by: "Martin Galway", path: "MUSICIANS/G/Galway_Martin/Wizball.sid", song: 7 },
  { title: "Commando", by: "Rob Hubbard", path: "MUSICIANS/H/Hubbard_Rob/Commando.sid" },
];

const $ = (s) => document.querySelector(s);
const esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
const url = (u) => (/^https?:\/\//.test(u || "") ? esc(u) : "");      // only web links from the catalog's data
const kib = (n) => `${Math.round(n / 1024)} KiB`;
const sectors = (n) => Math.ceil(n / PAGE) * PAGE;
const vparts = (v) => String(v || "").replace(/^v/, "").split(/[.+-]/).map((x) => parseInt(x, 10) || 0);
function vcmp(a, b) {
  const x = vparts(a), y = vparts(b);
  for (let i = 0; i < Math.max(x.length, y.length); i++) if ((x[i] || 0) !== (y[i] || 0)) return (x[i] || 0) - (y[i] || 0);
  return 0;
}
// a development build: 0.0 (an older one), else its source, git's short hash (2dcbfbf, 2dcbfbf+): no release to compare
const devBuild = (v) => !!v && !/^\d+\.\d+(\.\d+)?$/.test(v) || v === "0.0";
const fail = (code) => Object.assign(new Error(code), { code });

const S = {
  mods: [], index: null, midi: null, dev: null, devErr: null, connecting: false, gone: false,
  busy: null, msg: {}, filter: "all", kind: "any", q: "", hover: null, tryit: null, trying: null,
};

// ------------------------------------------------------------------ the inline question ---

const dlg = $("#ask");
export function ask(text, yes = "Yes") {
  return new Promise((resolve) => {
    $("#ask-text").textContent = text;
    $("#ask-yes").textContent = yes;
    dlg.returnValue = "";
    dlg.addEventListener("close", () => resolve(dlg.returnValue === "yes"), { once: true });
    dlg.showModal();
    $("#ask-yes").focus();
  });
}

// ------------------------------------------------------------------ the catalog's data ---

// How often each module was added from this page (counter/, a Cloudflare Worker): a count per module and day,
// no address, no cookie. Do Not Track is respected; a counter that is down changes nothing here.
const COUNTER = "https://counter.botbox.se";
const dnt = () => navigator.doNotTrack === "1" || window.doNotTrack === "1";
async function counts() {
  try {
    const r = await fetch(`${COUNTER}/counts`);
    return r.ok ? (await r.json()).counts || {} : {};
  } catch (_) { return {}; }
}
function countAdd(m) {
  if (dnt()) return;
  try {
    fetch(`${COUNTER}/add`, { method: "POST", keepalive: true, headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ m: m.id }) }).catch(() => {});
  } catch (_) { /* never in the way of an install */ }
}

async function load() {
  S.counts = {};
  counts().then((c) => { S.counts = c; if (S.mods) renderCatalog(); });
  const [mods, index, tryit] = await Promise.all([
    fetch("modules/modules.json", { cache: "no-cache" }).then((r) => { if (!r.ok) throw new Error(`modules.json: HTTP ${r.status}`); return r.json(); }),
    catalog().catch(() => null),              // fw/index.json: on the published site (tools/site_packages.py)
    tryIndex(),                               // tryit/index.json: on the published site (tools/tryit.py)
  ]);
  S.index = index;
  S.tryit = tryit;
  S.mods = Object.entries(mods).map(([id, m]) => ({ id, ...m, addon: !m.packaged, tags: m.tags || [], packs: m.packs || [] }));
  S.packs = new Map();
  await Promise.all([...new Set(S.mods.flatMap((m) => m.packs))].map(async (file) => {
    const p = { file, available: false };
    S.packs.set(file, p);
    const e = index && index.datapacks && index.datapacks[file];
    if (e) { Object.assign(p, { entry: e, name: e.name, size: e.size, version: e.version, available: true }); return; }
    try {                                      // a local copy of the page: its header for its name (and its size)
      const r = await fetch(`modules/${encodeURIComponent(file)}`, { headers: { Range: "bytes=0-79" }, cache: "no-cache" });
      if (!r.ok) return;
      const head = new Uint8Array(await r.arrayBuffer());
      const total = r.status === 206 ? Number(((r.headers.get("content-range") || "").split("/")[1])) : head.length;
      Object.assign(p, { name: moduleInfo(head).name, size: total || null, available: !!total });
    } catch (_) { /* not available */ }
  }));
  await Promise.all(S.mods.filter((m) => m.addon).map(async (m) => {
    const e = index && index.modules && index.modules[m.id];
    if (e) {                                   // the site's checked copy: its size, version and name
      Object.assign(m, { entry: e, size: e.size, version: e.version, module: e.name || m.module, available: true });
      return;
    }
    if (!m.file) { m.available = false; return; }
    try {                                      // a local copy of the page: the file next to modules.json
      const r = await fetch(`modules/${encodeURIComponent(m.file)}`, { method: "HEAD", cache: "no-cache" });
      m.available = r.ok;
      if (r.ok) m.size = Number(r.headers.get("content-length")) || null;
    } catch (_) { m.available = false; }
  }));
  for (const m of S.mods) {
    if (m.packs.some((f) => !S.packs.get(f).available)) m.available = false;   // (a synth without its pack: no button)
    if (m.addon && m.size && roomFor(m).total > LARGE && !m.tags.includes(LARGE_TAG)) m.tags.push(LARGE_TAG);
  }
}

// a synth's data packs (S.packs' entries), and the room it needs: all of it, or (now) without the packs on the device;
// big: its biggest piece (each goes into one free piece of the deploy area)
const packsOf = (m) => (m.packs || []).map((f) => S.packs.get(f)).filter(Boolean);
function roomFor(m, now = false) {
  const parts = [m.size || 0, ...packsOf(m).filter((p) => !(now && packHere(p.name))).map((p) => p.size || 0)].map(sectors);
  return { total: parts.reduce((a, n) => a + n, 0), big: Math.max(0, ...parts) };
}
const packText = (m) => packsOf(m).map((p) => `${p.name || p.file} (${kib(p.size || 0)})`).join(", ");

async function moduleBlob(m) {
  if (m.loaded) return m.loaded;
  if (m.entry) m.loaded = await loadModule(m.entry);     // checked against the SHA-256 and ABI of index.json
  else {
    const r = await fetch(`modules/${encodeURIComponent(m.file)}`);
    if (!r.ok) throw new Error(`${m.file}: HTTP ${r.status}`);
    const blob = new Uint8Array(await r.arrayBuffer());
    m.loaded = { blob, info: moduleInfo(blob) };
  }
  return m.loaded;
}

// ------------------------------------------------------------------ the device ---

const latest = () => (S.index && S.index.firmwares && S.index.firmwares["fm1-dock"]) || null;
const dock = () => (S.dev && S.dev.dock) || null;
const boardOf = () => BOARD[(S.dev && S.dev.board) || "fm1"];
// the add-on room of the connected fm1-dock: every area's, the image's room too (HELLO's room); an older one: its board's
const roomOf = (d) => (d && d.hello && d.hello.room) || boardOf().area;
const devName = () => (S.dev && S.dev.board ? BOARD[S.dev.board].name : "FM-1");
const onDevice = (m) => { const d = dock(); return d ? d.modules.find((x) => x.name === m.module && !isPack(x)) : null; };
const isPack = (x) => x.kind === "pack" || x.kind === "pack (image)";       // (LIST's kinds 6 and 7: data, not a synth)
const packHere = (name) => { const d = dock(); return !!d && d.modules.some((x) => x.name === name && isPack(x)); };
// the catalog's synths that list the data pack of this name
const usersOf = (name) => S.mods.filter((m) => packsOf(m).some((p) => p.name === name));

async function midiAccess() {
  if (S.midi) return S.midi;
  if (!navigator.requestMIDIAccess) throw fail("nomidi");
  try { S.midi = await navigator.requestMIDIAccess({ sysex: true }); } catch (_) { throw fail("denied"); }
  // a device unplugged or replugged: only noted here, never answered with MIDI (an install may be under way)
  const ids = () => [...S.midi.inputs.values()].filter((p) => p.state === "connected").map((p) => p.id).sort().join();
  let seen = ids();
  S.midi.addEventListener("statechange", () => {
    const now = ids();
    if (now === seen) return;
    seen = now;
    if (document.querySelector("[data-fm1-install][data-busy]")) return;   // (an install restarts the device: its own line says how far)
    if (S.dev && !S.busy && !S.connecting) { S.gone = true; renderDevice(); }
  });
  return S.midi;
}

const ACCESS = {
  nomidi: "This browser has no Web MIDI: open the page in Chrome or Edge on a computer, or Chrome on Android. No browser on an iPhone or iPad has it.",
  denied: "MIDI (SysEx) was not allowed. Allow MIDI for this site (the icon at the left of the address bar), reload the page and press Connect again.",
};

async function connect({ log = true } = {}) {
  if (S.connecting) return;
  S.connecting = true; S.gone = false;
  renderDevice();
  try {
    const keep = S.dev && S.dev.dock ? S.dev.dock.version : null;
    S.dev = await inspectDevice(await midiAccess(), { log });
    if (!log && S.dev.dock && !S.dev.dock.version) S.dev.dock.version = keep;
    S.devErr = null;
  } catch (e) {
    S.dev = null;
    if (e.code === "notfound" && S.midi) e.detail = portsSeen(S.midi);
    S.devErr = ACCESS[e.code] || explain(e);
    console.error(e);
  }
  S.connecting = false;
  renderDevice();
  renderCatalog();
}

// one primary button at a time: Connect until a device answered, then Install while there is something to install
function emphasis() {
  const d = dock(), rel = latest(), dv = S.dev;
  const install = !!dv && (dv.ota || (!!dv.identity && !d) || (!!d && !!d.version && !devBuild(d.version) && !!rel && vcmp(d.version, rel.version) < 0));
  $("#dev-connect").classList.toggle("primary", !dv || (!dv.identity && !d));
  const ib = document.querySelector("[data-fm1-install] button");
  if (ib) ib.classList.toggle("primary", install);
  const hero = $("#hero-connect");
  if (!hero) return;
  hero.disabled = !navigator.requestMIDIAccess || S.connecting || !!S.busy;
  hero.textContent = S.connecting ? "Asking the device…" : d ? `${devName()} connected · fm1-dock ${d.version || ""}`.trim()
    : dv && dv.identity ? `${devName()} connected` : "Connect your FM-1 or SMK-37";
  hero.classList.toggle("primary", !d);
}

function renderDevice() {
  const pill = $("#dev-pill"), info = $("#dev-info"), btn = $("#dev-connect");
  btn.disabled = S.connecting || !!S.busy;
  btn.textContent = S.dev ? "Check again" : "Connect over USB";
  emphasis();
  renderLeave();
  if (S.connecting) {
    pill.textContent = "asking…"; pill.className = "pill";
    info.innerHTML = `<p class="say">Asking the device what it runs…</p>`;
    return;
  }
  if (S.devErr) {
    pill.textContent = "not connected"; pill.className = "pill bad";
    info.innerHTML = `<p class="say bad">${esc(S.devErr)}</p>${HELP_LINK}`;
    return;
  }
  const dv = S.dev;
  if (!dv) { pill.textContent = "not connected"; pill.className = "pill"; info.innerHTML = ""; return; }
  const gone = S.gone ? `<p class="say bad">The device went away or came back (a reset, or the cable): press Check again.</p>` : "";
  if (!dv.identity && !dv.dock) {
    pill.textContent = "no device"; pill.className = "pill bad";
    info.innerHTML = `<p class="say bad">No FM-1 or SMK-37 answered. Switch it on and plug it in with a USB data cable (a
      charge-only cable powers it but carries no data). Close other programs and tabs that use MIDI (the Firmware Hub, a
      DAW, M-VAVE's app): on Windows only one at a time can have the FM-1. Then press Check again.${S.midi ? esc(portsSeen(S.midi)) : ""}</p>
      ${HELP_LINK}`;
    return;
  }
  const name = devName();
  if (dv.ota) {
    pill.textContent = "update mode"; pill.className = "pill bad";
    info.innerHTML = `${gone}<p class="say bad">The ${esc(name)} is in update mode (${esc(dv.identity)}): an install was cut off.
      Press Install fm1-dock below to finish it.</p>`;
    return;
  }
  if (!dv.dock) {
    const ours = /_921$/.test(dv.identity || "");      // (fm1-dock's identity, on the FM-1 and the SMK-37)
    pill.textContent = ours ? `${name}, fm1-dock not answering` : `${name}, no fm1-dock`; pill.className = ours ? "pill bad" : "pill";
    info.innerHTML = `${gone}<table class="dev-table"><tr><th>Device</th><td>${esc(name)} <span class="dim mono">${esc(dv.identity)}</span></td></tr>
      <tr><th>Firmware</th><td>${ours ? "fm1-dock's identity, but fm1-dock did not answer" : "not fm1-dock"}</td></tr></table>
      ${ours ? `<p class="say bad" style="margin-top:10px">Its updater answers, fm1-dock does not. If its screen says
      <b>USB RESCUE</b> (OCT− held at power-on), that is why: there it can only be installed on, and its add-ons cannot be
      listed or removed. Switch it off, then on without holding a key (or with OCT+ held: the safe start, the sine only),
      and press Check again.</p>${HELP_LINK}`
      : `<p class="dim small" style="margin:10px 0 0">Install fm1-dock below. Its own firmware, or any other, is one install away
      on the <a href="https://thefirmwarehub.com">FM-1 Firmware Hub</a>.</p>`}`;
    return;
  }
  const d = dv.dock, rel = latest(), i = d.info;      // (i: INFO's record; null from an fm1-dock before it)
  let ver = d.version ? `fm1-dock ${esc(d.version)}` : "fm1-dock";
  if (i && i.build && i.build !== i.version) ver += ` <span class="dim mono">(${esc(i.build)})</span>`;
  let state = "";
  if (devBuild(d.version)) state = `<span class="pill">a development build</span>`;
  else if (d.version && rel) state = vcmp(d.version, rel.version) >= 0 ? `<span class="pill ok">up to date</span>`
    : `<span class="pill acc">${esc(rel.version)} is out</span>`;
  else if (!d.version) ver += ` <span class="dim small">(its version is no longer in the log)</span>`;
  const packNote = (m) => { const u = usersOf(m.name).map((x) => x.title); return `data pack${u.length ? ` of ${u.join(", ")}` : ""}`; };
  const mods = d.modules.map((m) => `<span class="${isAdded(m) ? "added" : ""}${m.index === d.hello.cur ? " cur" : ""}${isPack(m) ? " pack" : ""}"
    title="${isPack(m) ? esc(packNote(m)) : esc(m.kind)}${m.at ? ` v${m.version}, ${kib(m.size)}` : ""}${m.index === d.hello.cur ? ", playing" : ""}">${esc(m.name)}${isPack(m) ? ` <small>(${esc(packNote(m))})</small>` : ""}</span>`).join("");
  pill.textContent = `${name} · fm1-dock`; pill.className = "pill ok";
  info.innerHTML = `${gone}<table class="dev-table">
    <tr><th>Device</th><td>${esc(name)} <span class="dim mono">${esc(dv.identity || "")}</span></td></tr>
    <tr><th>Firmware</th><td><div class="dev-row">${ver} ${state}</div></td></tr>
    ${i ? `<tr><th>Hardware</th><td>${esc(i.model)} · ${esc(i.soc)}, ${i.cores} CPU core${i.cores > 1 ? "s" : ""} · flash
      <span class="mono">${esc(i.flashId)}</span>${i.flashSize ? `, ${kib(i.flashSize)}` : ""}</td></tr>` : ""}
    <tr><th>Modules</th><td><div class="dev-mods">${mods}</div></td></tr>
    <tr><th>Room for add-ons</th><td>${kib(d.hello.free)} free of ${kib(roomOf(d))}${i ? `, the largest piece ${kib(i.largest)}` : ""}</td></tr></table>
    ${i && i.bleOn && i.bleAdded === false ? `<p class="say">Bluetooth is ON on this ${esc(name)}, but from fm1-dock 1.1 it is an
      add-on: add <a href="#mod-ble"><b>BLUETOOTH</b></a> from the catalog to have Bluetooth MIDI again.</p>` : ""}`;
}

const HELP_LINK = `<p class="dim small" style="margin:10px 0 0">Still stuck? <a href="#help">When the page cannot reach the
  device</a>: the cable, the browser, MIDI permission, the safe start and the USB rescue.</p>`;

// ------------------------------------------------------------------ back to another firmware ---
// fm1-dock refuses an install over its add-ons (ota.c ota_keep_check), also one of another firmware, which replaces them
// anyway: step 4 takes them all out, the presets offered to a file first (the Presets box), then the Hub installs.

function renderLeave() {
  const el = $("#leave-act");
  if (!el) return;
  const d = dock(), added = d ? d.modules.filter(isAdded) : [];
  const off = !!S.busy || S.connecting;
  let html;
  if (S.leaveMsg && S.leaveMsg.cls === "ok" && !added.length) {
    html = "";                                  // (its Done says it)
  } else if (!d) {
    const id = S.dev && S.dev.identity;
    html = `<p class="say">${!id ? "Connect first (step 1): the page then shows what stands in the way."
      : S.dev.ota ? `This ${esc(devName())} is in update mode: finish that install first (step 2).`
      : /_921$/.test(id) ? `fm1-dock does not answer (the USB rescue?): switch the ${esc(devName())} on without holding a key and press Check again; the page then shows its add-ons.`
      : `This ${esc(devName())} does not run fm1-dock now: nothing of fm1-dock stands in the way.`}</p>`;
  } else if (!added.length) {
    html = `<p class="say ok">Nothing added: nothing stands in the way. Install the other firmware with the
      <a href="https://thefirmwarehub.com">FM-1 Firmware Hub</a> or M-VAVE's M-Upgrade.</p>`;
  } else {
    const n = added.length;
    html = `<p class="say">${n} add-on${n > 1 ? "s" : ""} on this ${esc(devName())}: ${esc(list(added.map((m) => m.name)))}.
      fm1-dock refuses another firmware over ${n > 1 ? "them" : "it"}.</p>
      <div class="dev-row"><button type="button" class="btn small" id="leave-backup"${off || !(d.banks && d.banks.banks.some((b) => b.name)) ? " disabled" : ""}>Back up presets</button>
      <button type="button" class="btn small danger" id="leave-go"${off ? " disabled" : ""}>${S.busy === "leave" ? "Removing…" : `Remove all ${n} add-on${n > 1 ? "s" : ""}`}</button></div>`;
  }
  if (S.leaveMsg) html += `<p class="say ${S.leaveMsg.cls || ""}" role="status">${esc(S.leaveMsg.text)}</p>`;
  el.innerHTML = html;
}

async function leave() {
  const d = dock();
  if (S.busy || !d) return;
  const added = d.modules.filter(isAdded).map((m) => m.name);
  if (!added.length) return;
  const n = added.length;
  if (!await ask(`Remove all ${n} add-on${n > 1 ? "s" : ""} (${list(added)}) from the fm1-dock on the ${devName()}? Then any other firmware installs.
    Coming back to fm1-dock later, add them again from the catalog. Their presets stay on the unit until another firmware
    overwrites them: Back up presets first if you want them.`.replace(/\s+/g, " "), "Remove all")) return;
  S.busy = "leave";
  S.leaveMsg = { text: "Removing…" };
  renderDevice(); renderCatalog();
  try {
    const left = await removeAddons(await midiAccess(), added, (i, of, name) => {
      if (name) { S.leaveMsg = { text: `Removing ${name} (${i + 1} of ${of})…` }; renderLeave(); }
    });
    S.leaveMsg = left.length ? { text: `Still on the device: ${list(left)}. Press Remove all again, or remove ${left.length > 1 ? "them" : "it"} in the meter below.`, cls: "bad" }
      : { text: `Done: no add-ons left. Install the other firmware with the FM-1 Firmware Hub or M-Upgrade now; fm1-dock no longer stands in the way.`, cls: "ok" };
  } catch (e) {
    S.leaveMsg = { text: ACCESS[e.code] || explain(e), cls: "bad" };
    console.error(e);
  }
  S.busy = null;
  await connect({ log: !(dock() && dock().version) });
}

function renderRelease() {
  const rel = latest(), tag = $("#rel-ver"), prov = $("#prov");
  const shield = `<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><path d="M12 3 4 6v6c0 5 3.5 8 8 9 4.5-1 8-4 8-9V6z"/><path d="m9 12 2 2 4-4"/></svg>`;
  const relLink = rel && rel.release ? url(rel.release) : `${REPO}/releases/latest`;
  if (rel) { tag.textContent = rel.version; tag.hidden = false; }
  const signed = rel && vcmp(rel.version, SIGNED_FROM.join(".")) >= 0;
  const what = rel ? `<a href="${relLink}">fm1-dock ${esc(rel.version)}</a>, the latest release` : `<a href="${relLink}">The latest release</a>`;
  prov.innerHTML = `${shield}<span>${what}, checked against GitHub's SHA-256 and its own checksums before anything is sent.
    ${signed ? `Built from source and signed on GitHub (<a href="https://github.com/zvenson/fm1-build">zvenson/fm1-build</a>),
      with a <a href="${REPO}/attestations">build attestation</a>.`
    : `From v0.7 on, releases are built from source and signed on GitHub
      (<a href="https://github.com/zvenson/fm1-build">zvenson/fm1-build</a>), with a build attestation.`}
    Also on the <a href="https://thefirmwarehub.com/#fw-fm1dock">FM-1 Firmware Hub</a>. SMK-37: <a href="${REPO}/blob/main/SMK37.md">read this first</a>.</span>`;
}

// ------------------------------------------------------------------ the meter ---

function renderMeter() {
  const el = $("#meter"), d = dock(), b = boardOf();
  const ghostOf = (total, free, largest) => {
    const m = S.hover;
    if (!m || !m.size || onDevice(m)) return null;
    const r = roomFor(m, true), need = r.total;
    return { m, need, fits: largest == null ? need <= total : r.big <= largest && need <= free, w: Math.min(need, free) };
  };
  let head, segs = [], free, total, largest = null, legend = [];
  if (!d) {
    total = b.area; free = total;
    head = `<h3>Room for add-ons</h3><span class="figs"><b>460 KiB</b> on an FM-1 with Standard (<b>780 KiB</b> with the Empty dock) · <b>440 KiB</b> on an SMK-37 (<b>760</b>), in pieces: an add-on needs one piece big enough</span>`;
  } else {
    total = roomOf(d); free = d.hello.free; largest = d.hello.largest;
    const sizeOf = (x) => {
      const c = isPack(x) ? [...S.packs.values()].find((p) => p.name === x.name && p.size) : S.mods.find((m) => m.module === x.name && m.size);
      return sectors(c ? c.size : x.size);
    };
    segs = d.modules.filter(isAdded).map((x) => ({ name: x.name, n: sizeOf(x), pack: isPack(x) }));
    const used = Math.max(0, total - free), sum = segs.reduce((a, s) => a + s.n, 0);
    if (sum > used && sum) segs.forEach((s) => { s.n = s.n * used / sum; });
    else if (used - sum > 8 * 1024) segs.push({ name: "other", n: used - sum, other: true });
    head = `<h3>Room for add-ons on your ${esc(b.name)}</h3><span class="figs"><b>${kib(used)}</b> used · <b>${kib(free)}</b> free
      (largest piece ${kib(largest)}) of ${kib(total)}${esc(b.note)}</span>`;
  }
  const g = ghostOf(total, free, largest);
  const pct = (n) => `${(100 * n / total).toFixed(2)}%`;
  const bar = (!d && !g ? `<span class="meter-empty">Connect your device to see what is on it</span>` : "") + segs.map((s) => `<div class="seg${s.other ? " other" : ""}" style="width:${pct(s.n)}" title="${esc(s.name)}: ${kib(s.n)}">${esc(s.name)}</div>`).join("")
    + (g ? `<div class="seg ghost${g.fits ? "" : " nofit"}" style="width:${pct(Math.max(g.w, total * 0.02))}" title="${esc(g.m.title)}: ${kib(g.need)}">${esc(g.m.title)}</div>` : "");
  legend = segs.map((s) => {
    if (s.other) return `<li><i class="other"></i>${esc(s.name)} <b>${kib(s.n)}</b></li>`;
    if (s.pack) {                               // a data pack: removed with its synth; on its own only if none on the device lists it
      const u = usersOf(s.name).filter((m) => onDevice(m));
      if (u.length) return `<li><i></i>${esc(s.name)} <b>${kib(s.n)}</b> <span class="dim">${esc(list(u.map((m) => m.title)))}'s data pack</span></li>`;
    }
    const m = meterMod(s.name), busy = S.busy === m.id;
    return `<li><i></i>${esc(s.name)}${s.pack ? ` <span class="dim">(a data pack)</span>` : ""} <b>${kib(s.n)}</b> <button type="button" class="btn small danger meter-rm" data-remove="${esc(s.name)}"`
      + `${S.busy ? " disabled" : ""} aria-label="Remove ${esc(s.name)}">${busy ? "Removing…" : "Remove"}</button></li>`;
  });
  if (g) legend.push(`<li><i class="ghost"></i>${esc(g.m.title)} would take <b>${kib(g.need)}</b>${packsOf(g.m).length ? ", with its data pack" : ""}${g.fits ? "" : ": it does not fit"}</li>`);
  const crowded = noRoom(g, free, largest, total);
  if (crowded) legend.push(`<li class="crowd">${crowded}</li>`);
  if (d) legend.push(`<li><i class="free"></i>free <b>${kib(free)}</b></li>`);
  else if (!g) legend.push(`<li>Point at an add-on's card to see how much room it takes.</li>`);
  const said = S.meterId && S.msg[S.meterId];
  el.innerHTML = `<div class="meter-h">${head}</div>
    <div class="meter-bar" role="img" aria-label="${d ? `${kib(total - free)} of ${kib(total)} used` : `${kib(total)}, nothing known yet`}">${bar}</div>
    <ul class="legend">${legend.join("")}</ul>` + (said ? `<p class="say meter-say ${said.cls || ""}">${esc(said.text)}</p>` : "");
}

// ------------------------------------------------------------------ the presets ---
// What the synths saved (their banks on the device), under the meter: a backup of all of it into a file, one synth's
// into a file for another unit, a file back onto the device, and a synth's presets deleted. The bytes are the
// synths' own; fm1-dock and this page only carry them (install/fm1install.js backupPresets).

function renderPresets() {
  const el = $("#presets"), d = dock();
  const said = S.presetMsg ? `<p class="say meter-say ${S.presetMsg.cls || ""}">${esc(S.presetMsg.text)}</p>` : "";
  if (!d) {
    el.innerHTML = `<div class="meter-h"><h3>Your presets</h3><span class="figs">Connect your device to back up, move or restore
      what you saved in the synths (fm1-dock 1.0 and later)</span></div>` + said;
    return;
  }
  if (!d.banks) {
    el.innerHTML = `<div class="meter-h"><h3>Your presets</h3><span class="figs">Backing up and restoring presets comes with
      fm1-dock 1.0; this ${esc(devName())} runs ${esc(d.version || "an older one")}</span></div>` + said;
    return;
  }
  const by = new Map();
  let orphans = 0;
  for (const b of d.banks.banks) {
    if (!b.name) { orphans++; continue; }
    const e = by.get(b.name) || { n: 0, size: 0 };
    e.n++; e.size += b.size;
    by.set(b.name, e);
  }
  const off = S.busy ? " disabled" : "";
  const rows = [...by].map(([name, e]) => `<li><i></i>${esc(name)} <b>${kib(e.size)}</b> in ${e.n} bank${e.n > 1 ? "s" : ""}
    <button type="button" class="btn small meter-rm" data-export="${esc(name)}"${off} aria-label="Export ${esc(name)}'s presets">Export</button>
    <button type="button" class="btn small danger meter-rm" data-wipe="${esc(name)}"${off} aria-label="Delete ${esc(name)}'s presets">Delete</button></li>`);
  if (orphans) rows.push(`<li><i class="other"></i>${orphans} bank${orphans > 1 ? "s" : ""} of synths no longer on the device
    <button type="button" class="btn small danger meter-rm" data-wipe=""${off}>Delete</button></li>`);
  if (!rows.length) rows.push(`<li>Nothing saved yet. A synth's presets show up here once you save in it on the device.</li>`);
  const used = d.banks.banks.length;
  // how each synth on the device saves (the catalog's "save": the steps on the device, or what it keeps instead)
  const how = d.modules.map((x) => [x.name, (S.mods.find((m) => m.module === x.name) || {}).save]).filter(([, t]) => t)
    .map(([name, t]) => `<li><b>${esc(name)}</b>: ${esc(t)}</li>`);
  const howto = how.length ? `<details class="presets-how"${by.size ? "" : " open"}><summary>How to save in each synth on this ${esc(devName())}</summary>
      <ul>${how.join("")}</ul>${S.dev && S.dev.board === "smk37" ? `<p class="dim">The names are the FM-1's. On the SMK-37: SAVE is BT, PRESETS is K4,
      SELECT is K2, ALGORITHM is K3, GLO is GLOBE, HOME is PATCH.</p>` : ""}</details>` : "";
  el.innerHTML = `<div class="meter-h"><h3>Presets on your ${esc(devName())}</h3><span class="figs"><b>${used}</b> of ${d.banks.slots}
      banks used</span></div>
    <div class="presets-act">
      <button type="button" class="btn small" id="pr-backup"${off || (by.size ? "" : " disabled")}>${S.busy === "presets" ? "Working…" : "Back up all to a file"}</button>
      <label class="btn small${S.busy ? " disabled" : ""}">Restore from a file…<input type="file" id="pr-file" accept=".hbk" hidden${off}></label>
      <span class="dim">A <code>.hbk</code> file holds the presets of one synth or of all. Restoring replaces those synths' presets on the device.</span>
    </div>
    <ul class="legend">${rows.join("")}</ul>${howto}` + said;
}

function saveFile(bytes, name) {
  const a = Object.assign(document.createElement("a"), { href: URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" })), download: name });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 30000);
}

// one of the presets' actions, with the device asked again after it; fn -> the line to say, or null when cancelled
async function presets(fn) {
  if (S.busy) return;
  S.busy = "presets";
  S.presetMsg = null;
  renderCatalog();
  renderDevice();
  try {
    const text = await fn(await midiAccess());
    S.presetMsg = text === null ? { text: "Cancelled: nothing was changed." } : { text, cls: "ok" };
  } catch (e) {
    S.presetMsg = { text: ACCESS[e.code] || explain(e), cls: "bad" };
    console.error(e);
  }
  S.busy = null;
  await connect({ log: !(dock() && dock().version) });
}

const list = (a) => (a.length > 1 ? `${a.slice(0, -1).join(", ")} and ${a.at(-1)}` : a[0] || "");
const backup = (name) => presets(async (midi) => {
  const r = await backupPresets(midi, name);
  const file = name ? `${name.replace(/[^\w.-]+/g, "_")}-presets.hbk` : `fm1-dock-presets-${new Date().toISOString().slice(0, 10)}.hbk`;
  saveFile(r.bytes, file);
  return `Saved ${file}: the presets of ${list(r.names)}.` + (r.left ? ` Not in it: ${r.left} bank${r.left > 1 ? "s" : ""} of synths that are no longer on the device.` : "");
});
const restore = (bytes) => presets(async (midi) => {
  const r = await restorePresets(midi, bytes, (q) => ask(q, "Replace"));
  if (!r) return null;
  return `Restored the presets of ${list(r.names)}.` + (r.missing.length ? ` Left out, not on the device (add the synth, then restore again): ${list(r.missing)}.` : "");
});
const wipe = (name) => presets(async (midi) => {
  const n = await deletePresets(midi, name || null, (q) => ask(q, "Delete"));
  return n === null ? null : name ? `Deleted ${name}'s presets.` : `Deleted ${n} bank${n > 1 ? "s" : ""}.`;
});

// the catalog's module of a deployed one, by its name on the device; one the catalog does not know gets a stand-in
function meterMod(name) {
  const x = dock() && dock().modules.find((y) => y.name === name);
  return S.mods.find((m) => m.module === name)
    || { id: `dev:${name}`, module: name, title: name, addon: true, tags: [], size: x ? x.size : 0 };
}

// the add-ons that would not fit: with a device, those over its largest free piece now, and with an add-on pointed at, those
// that fit now but not after it (its room taken from the largest piece: a fair guess, the deploy picks the first gap)
function noRoom(g, free, largest, total) {
  const room = largest == null ? total : largest;
  const out = (left) => S.mods.filter((m) => m.addon && m.available && m.size && !onDevice(m) && (!g || m !== g.m)
    && roomFor(m, true).big > left).map((m) => m.title);
  const names = (l) => l.length > 4 ? `${l.slice(0, 4).map(esc).join(", ")} and ${l.length - 4} more` : l.map(esc).join(", ");
  if (g && g.fits) {
    const now = new Set(out(room)), after = out(room - g.need).filter((x) => !now.has(x));
    if (after.length) return `After ${esc(g.m.title)}, no room left for ${names(after)}`;
  }
  if (largest != null && !g) {
    const l = out(room);
    if (l.length) return `Too big for the free room now: ${names(l)}`;
  }
  return "";
}

// ------------------------------------------------------------------ the cards ---

function chips() {
  const kinds = [["all", "All"], ["builtin", "Built in"], ["addon", "Add-ons"]];
  if (dock()) kinds.push(["here", `On my ${devName()}`]);
  if (!kinds.some(([k]) => k === S.filter)) S.filter = "all";
  const chip = (attr, cur) => ([k, label]) =>
    `<button type="button" class="chip" ${attr}="${esc(k)}" aria-pressed="${cur === k}">${esc(label)}</button>`;
  $("#kinds").innerHTML = kinds.map(chip("data-f", S.filter)).join("");
  $("#chips").innerHTML = KINDS.map(chip("data-k", S.kind)).join("");
}

function shown(m) {
  const f = S.filter;
  if (f === "builtin" && m.addon) return false;
  if (f === "addon" && !m.addon) return false;
  if (f === "here" && !onDevice(m)) return false;
  if (S.kind !== "any" && m.kind !== S.kind) return false;
  if (!S.q) return true;
  const hay = [m.title, m.module, m.by, m.description, m.more, m.voices, m.license, ...m.tags].join(" ").toLowerCase();
  return S.q.toLowerCase().split(/\s+/).every((w) => hay.includes(w));
}

function card(m) {
  const shot = m.screenshot
    ? `<img src="${esc(m.screenshot)}" width="480" height="480" alt="${esc(m.alt || `${m.title}'s screen`)}" loading="lazy">`
    : `<div class="noshot" role="img" aria-label="No screenshot of ${esc(m.title)} yet"><b>${esc(m.title)}</b><small>no screenshot yet</small></div>`;
  const kind = m.builtin ? "In the host" : m.packaged ? "Built in" : "Add-on";
  const by = m.author_url ? `<a href="${url(m.author_url)}">${esc(m.by)}</a>` : esc(m.by);
  const links = [m.original && `<a href="${url(m.original)}">original</a>`,
    m.hub && `<a href="https://thefirmwarehub.com/#fw-${encodeURIComponent(m.hub)}" title="its own firmware on the FM-1 Firmware Hub">the Hub</a>`,
    ...(m.links || []).map((l) => url(l.url) && `<a href="${url(l.url)}">${esc(l.label)}</a>`)].filter(Boolean);
  const size = m.addon ? (m.size ? kib(m.size) + (packsOf(m).length ? `, and its data pack ${packText(m)}` : "") : "—") : m.builtin ? "in the host" : m.size_kib ? `${m.size_kib} KiB, in the package` : "in the package";
  const big = m.addon && m.size && roomFor(m).total > LARGE, withPack = packsOf(m).length > 0;
  const badges = [m.addon && m.size && `<span class="badge size${big ? " big" : ""}" title="${big ? esc(largeNote(m)) : withPack ? "Its room in the add-on area, its data pack's too" : "Its room in the add-on area"}">${kib(roomFor(m).total)}${big ? " · big" : ""}</span>`,
    withPack && `<span class="badge pack" title="It comes with read-only data it needs (${esc(packText(m))}): added and removed with it">+ data pack</span>`,
    m.untested && `<span class="badge untested" title="Runs in the emulator and its tests; not yet played on a real FM-1">Not yet tried on hardware</span>`].filter(Boolean);
  const a = document.createElement("article");
  a.className = `mod ${m.addon ? "addon" : "builtin"}`;
  a.dataset.id = m.id;
  a.id = `mod-${m.id}`;
  if (/^#[0-9a-f]{3,8}$/i.test(m.accent || "")) a.style.setProperty("--mod", m.accent);
  a.setAttribute("aria-labelledby", `m-${m.id}`);
  a.innerHTML = `<div class="shot">${shot}${badges.length ? `<div class="badges">${badges.join("")}</div>` : ""}</div>
    <div class="mod-body">
      <div class="mod-head">
        <h3 id="m-${esc(m.id)}">${esc(m.title)}${m.addon && m.available && m.version ? `<span class="ver">${esc(m.version)}</span>` : ""}</h3>
        <span class="kind">${kind}</span>
      </div>
      <p class="by">by ${by}</p>
      <ul class="tags" aria-label="Tags">${m.tags.map((t) => `<li${t === LARGE_TAG ? ` class="large" title="${esc(largeNote(m))}"` : ""}>${esc(t)}</li>`).join("")}</ul>
      <div class="mod-desc"><p class="desc">${esc(m.description)}${m.more ? ` <button type="button" class="more-btn" aria-expanded="false" aria-controls="more-${esc(m.id)}">More</button>` : ""}</p>${m.more ? `<p class="more" id="more-${esc(m.id)}" hidden>${esc(m.more)}</p>` : ""}</div>
      <dl class="facts"><dt>Voices</dt><dd>${esc(m.voices || "—")}</dd><dt>Size</dt><dd>${esc(size)}</dd><dt>Licence</dt><dd>${esc(m.license || "—")}</dd>${m.addon && S.counts && S.counts[m.id] ? `<dt>Installed</dt><dd title="How many times it was installed from this page (approximate; installs with the tools are not counted)">${S.counts[m.id]} time${S.counts[m.id] === 1 ? "" : "s"}</dd>` : ""}</dl>
      <p class="links">${links.join("")}</p>
      <div class="act"></div>
    </div>`;
  a.querySelector(".act").append(...actions(m));
  const more = a.querySelector(".more-btn");     // the rest of a long description, under it, on request
  if (more) more.addEventListener("click", () => {
    const open = more.getAttribute("aria-expanded") !== "true";
    more.setAttribute("aria-expanded", String(open));
    more.textContent = open ? "Less" : "More";
    a.querySelector(".more").hidden = !open;
  });
  const hover = (on) => { if (!m.addon) return; S.hover = on ? m : (S.hover === m ? null : S.hover); renderMeter(); };
  a.addEventListener("mouseenter", () => hover(true));
  a.addEventListener("mouseleave", () => hover(false));
  a.addEventListener("focusin", () => hover(true));
  a.addEventListener("focusout", (e) => { if (!a.contains(e.relatedTarget)) hover(false); });
  return a;
}

// what a large add-on costs: much of an FM-1's room (296 KiB and what its package's image leaves), so little else fits beside it
function largeNote(m) {
  const n = kib(roomFor(m).total), w = packsOf(m).length ? " with its data pack" : "";
  if (!dock()) return `A big one: it takes ${n}${w}, a third to a half of an FM-1's room for add-ons, so only smaller ones fit beside it.`;
  return `A big one: it takes ${n}${w} of the FM-1's ${kib(roomOf(dock()))} for add-ons on its own, so only smaller ones fit beside it.`;
}

function button(text, cls, fn, disabled = false) {
  const b = Object.assign(document.createElement("button"), { type: "button", className: `btn ${cls}`, textContent: text, disabled });
  b.addEventListener("click", fn);
  return b;
}
function node(tag, cls, text) { return Object.assign(document.createElement(tag), { className: cls, textContent: text }); }

// the card's buttons and its line of state, for what is known of the device
function actions(m) {
  const out = [], msg = S.msg[m.id], name = devName(), d = dock(), here = onDevice(m);
  const row = node("div", "row2", "");
  const tryBtn = () => {
    const b = button(S.trying === m.id ? "Try again" : "Try it", "try", () => tryIt(m));
    b.title = `${m.title} in the emulator on this page: no ${name} needed`;
    return b;
  };
  const canTry = !!emulatorUrl(location.href, S.tryit, m.id);
  if (!m.addon) {
    row.append(node("span", `state${here ? " ok" : ""}`, here ? `✓ On your ${name}` : "Comes with fm1-dock"));
    if (canTry) row.append(tryBtn());
    out.push(row);
  } else if (!m.available) {
    row.append(node("span", "state", "Not on this page yet"));
    out.push(row, node("p", "note", "Coming soon to the catalog; until then, tools/dock.py deploy with its .dock."));
  } else {
    const busy = S.busy === m.id, other = S.busy && !busy;
    const missing = here ? packsOf(m).filter((p) => !packHere(p.name)) : [];
    if (here && isAdded(here)) {
      row.append(node("span", "state ok", "✓ Installed"), button(busy && !S.doing ? "Removing…" : "Remove", "danger", () => remove(m), !!S.busy));
      if (missing.length) row.append(button(busy && S.doing === "pack" ? "Adding…" : `Add its data pack`, "primary", () => add(m), !!S.busy));
      if (canTry) row.append(tryBtn());
      if (missing.length && !msg) out.push(node("p", "note warn", `Its data pack ${missing.map((p) => p.name).join(", ")} is not on your ${name}: it plays nothing without it.`));
    } else if (here) {
      row.append(node("span", "state ok", `✓ On your ${name} (in its package)`));
      if (canTry) row.append(tryBtn());
    } else {
      const r = roomFor(m, true), fits = !d || !m.size || fitsNow(m), pk = packsOf(m).filter((p) => !packHere(p.name));
      const withPk = pk.length ? `, with its data pack ${pk.map((p) => `${p.name} (${kib(sectors(p.size || 0))})`).join(", ")}` : "";
      const blocked = !navigator.requestMIDIAccess || (S.dev && !d) || !fits || other || busy;
      row.append(button(busy ? "Adding…" : `Add to my ${name}`, "primary wide", () => add(m), blocked));
      if (canTry) row.append(tryBtn());
      if (!msg) {
        const large = m.tags.includes(LARGE_TAG);
        if (S.dev && !d) out.push(node("p", "note", "Install fm1-dock first (above)."));
        else if (!fits) out.push(node("p", "note bad", `Needs ${kib(r.total)}${withPk.replace(/^,/, "")}; ${kib(d.hello.free)} are free, the largest piece ${kib(d.hello.largest)}. Remove another add-on first.`));
        else if (d && m.size) out.push(node("p", `note${large ? " warn" : ""}`, `Takes ${kib(r.total)} of the ${kib(d.hello.free)} free${withPk}.`
          + (large && boardOf() === BOARD.fm1 ? ` A big one: ${kib(r.total)} of the FM-1's ${kib(roomOf(d))} on its own.` : "")));
        else if (pk.length && !large) out.push(node("p", "note", `Comes with its data pack ${packText(m)}: added with it.`));
        else if (large) out.push(node("p", "note warn", largeNote(m)));
      }
    }
    out.unshift(row);
    if (busy) {
      const p = Object.assign(document.createElement("progress"), { max: 100, value: msg && msg.x ? Math.round(msg.x * 100) : 0 });
      p.setAttribute("aria-label", `${m.title}: sending`);
      out.push(p);
    }
  }
  if (m.imports && here) {                      // a file of the synth's own kind (FM6: DX7 SysEx)
    const l = document.createElement("label"), f = document.createElement("input");
    l.className = `btn small imp${S.busy ? " disabled" : ""}`;
    l.title = m.imports.what;
    Object.assign(f, { type: "file", accept: m.imports.accept, disabled: !!S.busy, className: "vh" });
    f.setAttribute("aria-label", `${m.title}: ${m.imports.label}`);
    f.addEventListener("change", () => { if (f.files[0]) importInto(m, f.files[0]); });
    l.append(m.imports.label, f);
    out.push(l, node("p", "note", m.imports.what));
  }
  if (msg) { const p = node("p", `note ${msg.cls || ""}`, msg.text); p.setAttribute("role", "status"); out.push(p); }
  return out;
}

function say(m, text, cls = "", x = null) {
  if (text === null) delete S.msg[m.id];
  else S.msg[m.id] = { text, cls, x };
  const a = document.querySelector(`.mod[data-id="${CSS.escape(m.id)}"]`);
  if (!a) return;
  const act = a.querySelector(".act"), p = act.querySelector("progress"), note = act.querySelector('[role="status"]');
  if (x !== null && p && note && !cls) { p.value = Math.round(x * 100); note.textContent = text; return; }   // (a deploy's progress)
  act.replaceChildren(...actions(m));
}

function renderCatalog() {
  chips();
  const list = S.mods.filter(shown), grid = $("#catalog");
  grid.replaceChildren(...list.map(card));
  if (!list.length) grid.innerHTML = `<p class="empty">No module matches. <button type="button" class="btn small" id="clear">Show all</button></p>`;
  $("#count").textContent = `${list.length} of ${S.mods.length} modules`;
  renderMeter();
  renderPresets();
}

async function add(m) {
  if (S.busy || S.connecting) return;
  if (!dock()) {                                // first what is on the device: then the card knows if it is there, if it fits
    await connect();
    const no = !dock() ? S.devErr || "No fm1-dock answered: see Your device, above." : onDevice(m) ? `Already on your ${devName()}.` : null;
    if (no) S.msg[m.id] = { text: no, cls: onDevice(m) ? "ok" : "bad" };
    if (no || (m.size && !fitsNow(m))) { renderCatalog(); return; }
  }
  S.busy = m.id;
  S.doing = onDevice(m) ? "pack" : null;
  S.msg[m.id] = { text: "Fetching the module…" };
  renderCatalog();
  renderDevice();
  try {
    const mod = await moduleBlob(m);
    const packs = await Promise.all(packsOf(m).map(packBlob));
    const midi = await midiAccess();
    say(m, `Looking for fm1-dock on the ${devName()}…`);
    const got = await addModule(midi, mod, (q) => ask(q, /^Update/.test(q) ? "Update" : "Add"),
      (x, t) => say(m, `Sending: ${t}`, "", x), packs);
    if (got === null) say(m, "Cancelled: nothing was sent.");
    else {
      say(m, `Done: ${got}${packs.length ? " and its data pack are" : " is"} in fm1-dock. Hold HOME on the ${devName()} and pick it.`, "ok");
      if (S.doing !== "pack") countAdd(m);      // (the synth once, never its pack)
    }
  } catch (e) {
    say(m, ACCESS[e.code] || explain(e), "bad");
    console.error(e);
  }
  S.busy = null;
  S.doing = null;
  await connect({ log: !(dock() && dock().version) });
}

// fits in the free room now: its biggest piece in the largest free one, and all of it (the packs on the device not
// counted) in what is free. (The pieces go first-fit, so a pair can still find no room for the second: the add then
// deletes what it added and says so.)
function fitsNow(m) {
  const d = dock(), r = roomFor(m, true);
  return !d || (r.big <= d.hello.largest && r.total <= d.hello.free);
}

async function packBlob(p) {
  if (p.loaded) return p.loaded;
  if (p.entry) p.loaded = await loadModule(p.entry);     // checked against the SHA-256 and ABI of index.json
  else {
    const r = await fetch(`modules/${encodeURIComponent(p.file)}`);
    if (!r.ok) throw new Error(`${p.file}: HTTP ${r.status}`);
    const blob = new Uint8Array(await r.arrayBuffer());
    p.loaded = { blob, info: moduleInfo(blob) };
  }
  return p.loaded;
}

async function importInto(m, file) {
  if (S.busy || S.connecting) return;
  S.busy = m.id;
  S.doing = "import";
  S.msg[m.id] = { text: `Sending ${file.name}…` };
  renderCatalog();
  renderDevice();
  try {
    const got = await importFile(await midiAccess(), m.module, new Uint8Array(await file.arrayBuffer()), (q) => ask(q, "Send"),
      (x) => say(m, `Sending ${file.name}…`, "", x), m.imports.warn);
    if (got === null) say(m, "Cancelled: nothing was sent.");
    else if (got === "kept") say(m, `✓ ${file.name} is in ${m.title}, after its own sounds on PRESETS, and it plays the first one.`, "ok");
    else say(m, `${m.title} plays ${file.name}, but could not keep it: it is gone at power-off. The preset banks are full: make room, then send it again.`, "bad");
  } catch (e) {
    say(m, ACCESS[e.code] || explain(e), "bad");
    console.error(e);
  }
  S.doing = null;
  S.busy = null;
  await connect({ log: !(dock() && dock().version) });
}

async function remove(m) {
  if (S.busy) return;
  S.busy = m.id;
  delete S.msg[m.id];
  renderCatalog();
  renderDevice();
  try {
    // its data packs go with it, but not one another synth on the device lists too
    const pk = packsOf(m).filter((p) => p.name && packHere(p.name)
      && !usersOf(p.name).some((o) => o !== m && onDevice(o)));
    const st = await removeModule(await midiAccess(), m.module, (q) => ask(q, "Remove"), pk.map((p) => p.name));
    const freed = sectors(m.size || 0) + pk.reduce((a, p) => a + sectors(p.size || 0), 0);
    if (st === null) say(m, "Cancelled: nothing was changed.");
    else if (st === "done") say(m, `Removed${pk.length ? `, with its data pack ${pk.map((p) => p.name).join(", ")}` : ""}: its ${kib(freed)} are free again.`, "ok");
    else say(m, `fm1-dock said: ${st}`, "bad");
  } catch (e) {
    say(m, ACCESS[e.code] || explain(e), "bad");
    console.error(e);
  }
  S.busy = null;
  await connect({ log: !(dock() && dock().version) });
}

// ------------------------------------------------------------------ try it, in the emulator ---

const emuFrame = $("#emulator iframe"), emuSay = $("#emu-say");
let emuWait = 0;

function emuNews(m, text, cls = "") {
  emuSay.hidden = false;
  emuSay.className = `say emu-say${cls ? ` ${cls}` : ""}`;
  const full = emulatorUrl(location.href, S.tryit, m.id, { embed: false });
  emuSay.replaceChildren(text, " ", Object.assign(document.createElement("a"), {
    href: full.href, target: "_blank", rel: "noopener", textContent: "Full page ↗" }));
}

// the emulator below, reloaded with fm1-dock and the module (installed: an add-on's flash from tools/tryit.py), picked
function tryIt(m) {
  const url = emulatorUrl(location.href, S.tryit, m.id);
  if (!url) return;
  if (S.trying && S.trying !== m.id) { delete S.msg[S.trying]; const prev = S.mods.find((x) => x.id === S.trying); if (prev) say(prev, null); }
  S.trying = m.id;
  const doing = m.addon ? `Installing ${m.title} in the emulator…` : `Starting ${m.title} in the emulator…`;
  say(m, doing);
  emuNews(m, doing);
  emuFrame.src = url.href;
  $(".emu-col").scrollIntoView({ behavior: matchMedia("(prefers-reduced-motion: reduce)").matches ? "auto" : "smooth", block: "start" });
  clearTimeout(emuWait);                       // (an emulator page that does not tell: an older one)
  emuWait = setTimeout(() => emuNews(m, `If the emulator has not started ${m.title}, press its Start.`), 20000);
}

addEventListener("message", (e) => {
  const n = tryOutNews(e, emuFrame.contentWindow, location.origin);
  const m = n && S.mods.find((x) => x.id === S.trying);
  if (!m) return;
  clearTimeout(emuWait);
  const what = m.addon ? `${m.title}, installed in its flash` : m.title;
  if (n.state === "loading") emuNews(m, `Fetching fm1-dock${m.addon ? ` and ${m.title}` : ""} for the emulator…`);
  else if (n.state === "booting") emuNews(m, `fm1-dock is starting in the emulator, with ${what}…`);
  else if (n.state === "start") {
    emuNews(m, `Press Start on the emulator: your browser wants a click before a page plays sound. ${m.title} comes up as it starts.`);
    say(m, "Press Start on the emulator below.");
  } else if (n.state === "error") {
    emuNews(m, `The emulator could not start ${m.title}: ${n.text || "an error"}.`, "bad");
    say(m, `The emulator could not start it: ${n.text || "an error"}.`, "bad");
  } else if (n.state === "playing") {
    emuNews(m, `${m.title} is playing in the emulator: the keys on its panel, or A W S E D F T G Y H U J on your
      keyboard (Z X: octave). HOME (the 7 key) opens the picker. Nothing here is saved.`.replace(/\s+/g, " "), "ok");
    say(m, "✓ Playing in the emulator below.", "ok");
    emuFrame.focus();                          // (the computer's keys to the emulator)
  }
});

// ------------------------------------------------------------------ start ---

$("#dev-connect").addEventListener("click", () => { S.leaveMsg = null; connect(); });
$("#leave-act").addEventListener("click", (e) => {
  const b = e.target.closest("button");
  if (!b || S.busy) return;
  if (b.id === "leave-go") leave();
  else if (b.id === "leave-backup") backup(null).then(() => { S.leaveMsg = S.presetMsg; renderLeave(); });
});
$("#meter").addEventListener("click", (e) => {      // Remove beside each add-on in the meter's legend
  const b = e.target.closest("[data-remove]");
  if (!b || S.busy) return;
  const m = meterMod(b.dataset.remove);
  S.meterId = m.id;
  remove(m);
});
$("#presets").addEventListener("click", (e) => {
  const b = e.target.closest("button");
  if (!b || S.busy) return;
  if (b.id === "pr-backup") backup(null);
  else if (b.dataset.export !== undefined) backup(b.dataset.export);
  else if (b.dataset.wipe !== undefined) wipe(b.dataset.wipe);
});
$("#presets").addEventListener("change", async (e) => {
  if (e.target.id !== "pr-file" || !e.target.files[0]) return;
  restore(new Uint8Array(await e.target.files[0].arrayBuffer()));
});
$("#hero-connect").addEventListener("click", () => {
  $("#install").scrollIntoView({ behavior: matchMedia("(prefers-reduced-motion: reduce)").matches ? "auto" : "smooth", block: "start" });
  connect();
});
$("#modules .toolbar").addEventListener("click", (e) => {
  const b = e.target.closest("[data-f], [data-k]");
  if (!b) return;
  if (b.dataset.f) S.filter = S.filter === b.dataset.f && b.dataset.f !== "all" ? "all" : b.dataset.f;
  else S.kind = S.kind === b.dataset.k && b.dataset.k !== "any" ? "any" : b.dataset.k;
  renderCatalog();
});
$("#catalog").addEventListener("click", (e) => {
  if (e.target.id === "clear") { S.filter = "all"; S.kind = "any"; S.q = ""; $("#q").value = ""; renderCatalog(); }
});
$("#q").addEventListener("input", (e) => { S.q = e.target.value.trim(); renderCatalog(); });
if (!navigator.requestMIDIAccess) {
  $("#nomidi").hidden = false; $("#dev-connect").disabled = true;
  $("#hero-connect").hidden = true; $("#hero-nomidi").hidden = false;
}

for (const el of document.querySelectorAll("[data-fm1-install]"))
  installButton(el, el.dataset.fm1Install, { buttonClass: "btn primary big", ask: (q) => ask(q, /^Remove/.test(q) ? "Remove and install" : "Install"),
    onDone: () => setTimeout(() => connect(), 2500), onChange: () => setTimeout(() => connect(), 2500) });
for (const el of document.querySelectorAll("[data-fm1-tunes]")) tuneButtons(el, VIDEO, { buttonClass: "btn" });

renderDevice();
try {
  await load();
} catch (e) {
  $("#catalog").innerHTML = `<p class="empty">The module list did not load (${esc(e.message)}).</p>`;
  console.error(e);
}
renderRelease();
renderCatalog();
emphasis();
if (/^#mod-/.test(location.hash)) { const el = document.getElementById(location.hash.slice(1)); if (el) el.scrollIntoView(); }
