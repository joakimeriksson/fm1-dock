// SPDX-License-Identifier: GPL-3.0-only
// VARIA's "Try it in the browser": fm1-emu's emulator (joakimeriksson.github.io/fm1-emu/, beside this site on the same
// origin) running fm1-dock with VARIA installed, the public set of 56 patches in its banks and the song Lift Off in its
// song banks. tools/tryit_varia.py makes the files in tryit/: the flash (?flash=, laid over the package's fresh flash),
// the script that opens the TRACKER page and plays the song (?script=: the unit's own buttons, nothing over MIDI), and
// the package they are made for (?package=, pinned: the release's own file). fm1-emu takes ?flash= and ?script= from
// its own origin only, so the emulator must be on this page's origin (locally: the two served side by side, as on
// GitHub Pages: /fm1-dock/ and /fm1-emu/). Nothing goes to a device, and nothing is kept in the browser.
//
// Mounts into <div id="tryit-app"> (docs/varia/index.html's #tryit section, or tryit.html).

const HERE = new URL(".", import.meta.url);
const FILES = new URL("tryit/", HERE);
export const EMU = new URL("../../fm1-emu/", HERE);     // fm1-emu's page: /fm1-emu/ beside /fm1-dock/

const BOARDS = {
  fm1: { label: "FM-1", page: "", ratio: "1280 / 900" },
  smk37: { label: "SMK-37", page: "smk37/", ratio: "1920 / 1010" },
};

// the emulator's URL for a board: song (the script plays Lift Off) or not (VARIA on its PLAY page); embed: the
// window-only view for the frame on this page
export function emulatorUrl(index, board, { song = true, embed = false } = {}) {
  const b = index && index.boards && index.boards[board];
  if (!b || !BOARDS[board]) return null;
  const u = new URL(BOARDS[board].page, EMU);
  const path = (f) => new URL(f, FILES).pathname;           // (a path: fm1-emu takes only its own origin's files)
  if (embed) u.searchParams.set("embed", "1");
  u.searchParams.set("package", new URL(b.package, FILES).href);
  u.searchParams.set("name", `${b.name} + VARIA`);
  u.searchParams.set("mhz", String(index.mhz || 240));
  u.searchParams.set("flash", path(b.flash));
  if (song && b.script) u.searchParams.set("script", path(b.script));
  return u;
}

const CSS = `
.vt-row { display: flex; flex-wrap: wrap; gap: 10px; align-items: center; }
.vt-seg { display: inline-flex; border: 1px solid var(--line); border-radius: 10px; overflow: hidden; }
.vt-seg button { font: inherit; font-size: 0.86rem; padding: 7px 14px; border: 0; background: transparent; color: var(--fg-2, var(--fg)); cursor: pointer; }
.vt-seg button[aria-pressed="true"] { background: var(--acc-soft); color: var(--acc-text); font-weight: 600; }
.vt-seg button + button { border-left: 1px solid var(--line); }
.vt-frame { margin-top: 14px; border-radius: var(--r, 14px); overflow: hidden; border: 1px solid var(--line); background: #18191b; }
.vt-frame iframe { width: 100%; height: 100%; border: 0; display: block; }
.vt-say { margin-top: 10px; }
.vt-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(260px, 1fr)); gap: 14px; margin-top: 16px; }
.vt-keys { margin: 0; padding-left: 1.1em; font-size: 0.88rem; color: var(--fg-2, var(--fg)); }
.vt-keys li { margin-bottom: 5px; }
.vt-keys kbd, .vt-k { font: 0.8rem var(--mono, monospace); padding: 1px 5px; border-radius: 5px; border: 1px solid var(--line-2, var(--line));
  background: var(--surface-2, var(--surface)); white-space: nowrap; }
.vt-links { font-size: 0.86rem; }
.vt-links a { white-space: nowrap; }
.vt-links a + a::before { content: "·"; color: var(--muted); margin: 0 8px; }
@media (max-width: 560px) { .vt-seg button { padding: 7px 10px; } }
`;

const HOW = {
  fm1: `
    <li><b>Notes:</b> click the keys, or <kbd>A</kbd> <kbd>W</kbd> <kbd>S</kbd> <kbd>E</kbd> <kbd>D</kbd> <kbd>F</kbd>
      <kbd>T</kbd> <kbd>G</kbd> <kbd>Y</kbd> <kbd>H</kbd> <kbd>U</kbd> <kbd>J</kbd> <kbd>K</kbd> on your keyboard;
      <kbd>Z</kbd> <kbd>X</kbd> the octave.</li>
    <li><b>The song:</b> <kbd>Space</kbd> is PLAY: stop and start it. HOME (<kbd>7</kbd>) goes back to VARIA's PLAY page.</li>
    <li><b>Patches:</b> on the PLAY page turn SELECT (<kbd>&larr;</kbd> <kbd>&rarr;</kbd>, or drag the knob):
      the 56 of the public set and VARIA's own 9.</li>
    <li><b>The knobs:</b> KNOB1&ndash;4 are cutoff, resonance, attack and release of every partial; drag them, or
      <kbd>,</kbd> <kbd>.</kbd> for KNOB1.</li>
    <li><b>The pages:</b> FX (<kbd>1</kbd>) steps MULTI, the DRUMS pages and the TRACKER; EDIT (<kbd>5</kbd>), ENV
      (<kbd>3</kbd>), LFO (<kbd>4</kbd>) and GLO (<kbd>6</kbd>) edit the patch.</li>`,
  smk37: `
    <li><b>Notes:</b> click the keys, or <kbd>A</kbd> <kbd>W</kbd> <kbd>S</kbd> <kbd>E</kbd> <kbd>D</kbd> <kbd>F</kbd>
      <kbd>T</kbd> <kbd>G</kbd> <kbd>Y</kbd> <kbd>H</kbd> <kbd>U</kbd> <kbd>J</kbd> <kbd>K</kbd>; <kbd>Z</kbd> <kbd>X</kbd>
      the octave. <kbd>1</kbd>&ndash;<kbd>8</kbd> hit the top pads: the drums.</li>
    <li><b>The song:</b> <kbd>Space</kbd> is SEQ PLAY: stop and start it. PATCH goes back to VARIA's PLAY page.</li>
    <li><b>Patches:</b> on the PLAY page turn K2 (<kbd>&uarr;</kbd> <kbd>&darr;</kbd>, or drag it): the 56 of the
      public set and VARIA's own 9.</li>
    <li><b>The knobs and faders:</b> K5&ndash;K8 are the page's four values (cutoff, resonance, attack, release on
      PLAY); the faders follow FADER BANK.</li>
    <li><b>The pages:</b> FX steps MULTI, the DRUMS pages and the TRACKER; PARA, CHORD, NOTE REPEAT and GLOBE edit the patch.</li>`,
};

function el(html) {
  const t = document.createElement("template");
  t.innerHTML = html.trim();
  return t.content.firstElementChild;
}

async function loadIndex(fetchFn = fetch) {
  try {
    const r = await fetchFn(new URL("index.json", FILES), { cache: "no-cache" });
    if (!r.ok) return null;
    const j = await r.json();
    return j && j.boards && j.boards.fm1 ? j : null;
  } catch (_) { return null; }
}

export async function mount(root = document.getElementById("tryit-app")) {
  if (!root) return;
  if (!document.getElementById("vt-css")) document.head.append(Object.assign(document.createElement("style"), { id: "vt-css", textContent: CSS }));
  const index = await loadIndex();
  if (!index) {
    root.replaceChildren(el(`<p class="dim">The emulator's files are not on this copy of the page; try it on
      <a href="https://joakimeriksson.github.io/fm1-dock/varia/#tryit">joakimeriksson.github.io/fm1-dock/varia/</a>.</p>`));
    return;
  }
  const S = { board: "fm1", song: true, running: false };
  const boards = Object.keys(BOARDS).filter((b) => index.boards[b]);
  root.replaceChildren(el(`<div>
    <div class="vt-row">
      <div class="vt-seg" role="group" aria-label="The unit">${boards.map((b) =>
        `<button type="button" data-board="${b}">${BOARDS[b].label}</button>`).join("")}</div>
      <div class="vt-seg" role="group" aria-label="How it starts">
        <button type="button" data-song="1">Play the demo song</button><button type="button" data-song="0">Just VARIA</button>
      </div>
    </div>
    <p class="dim small vt-what"></p>
    <div class="vt-row">
      <button type="button" class="btn primary" data-act="start">Start it here</button>
      <a class="btn" data-act="open" target="_blank" rel="noopener">Open the full emulator &#x2197;</a>
    </div>
    <div class="vt-frame" hidden><iframe title="VARIA in fm1-emu, the FM-1 emulator" allow="autoplay; fullscreen"></iframe></div>
    <p class="say vt-say" role="status" aria-live="polite" hidden></p>
    <div class="vt-grid">
      <div class="box"><div class="box-h"><h3>How to play</h3></div><ul class="vt-keys"></ul></div>
      <div class="box"><div class="box-h"><h3>What it needs</h3></div>
        <ul class="vt-keys">
          <li><b>A modern desktop browser</b> (Chrome, Edge, Firefox or Safari on a computer): the whole unit is emulated
            in the page, two cores at <b>${index.mhz || 240} MHz</b>. A recent laptop plays it in real time; a phone or an
            older computer stutters.</li>
          <li><b>A click first:</b> the browser plays sound only after one. If the emulator asks, press its
            <b>Start</b>.</li>
          <li>Nothing is installed and nothing is kept: reload and it starts fresh. It is fm1-dock ${esc(index.boards.fm1.name.replace(/^fm1-dock /, ""))}
            with VARIA, the <a href="https://github.com/joakimeriksson/fm1-dock/blob/main/modules/varia/sets/varia-public-56.md">public 56-patch set</a>
            and the song Lift Off, as they would be on a unit.</li>
        </ul>
        <p class="vt-links dim">The emulator: <a href="https://github.com/joakimeriksson/fm1-emu">fm1-emu</a></p>
      </div>
    </div>
  </div>`));
  const $ = (s) => root.querySelector(s);
  const frameBox = $(".vt-frame"), frame = $("iframe"), say = $(".vt-say");
  const tell = (text, cls = "") => { say.hidden = !text; say.className = `say vt-say${cls ? ` ${cls}` : ""}`; say.textContent = text; };

  function show() {
    for (const b of root.querySelectorAll("[data-board]")) b.setAttribute("aria-pressed", String(b.dataset.board === S.board));
    for (const b of root.querySelectorAll("[data-song]")) b.setAttribute("aria-pressed", String((b.dataset.song === "1") === S.song));
    const B = BOARDS[S.board], btn = S.board === "fm1" ? "FX eight times, GLO, PLAY" : "FX eight times, GLOBE, SEQ PLAY";
    $(".vt-what").textContent = S.song
      ? `VARIA on an emulated ${B.label}; after the boot it presses ${btn}: the TRACKER page plays Lift Off (128 BPM, 94 s). Then it is yours.`
      : `VARIA on an emulated ${B.label}, on its PLAY page: play it and turn through its 9 own patches and the 56 of the set.`;
    $("[data-act=open]").href = emulatorUrl(index, S.board, { song: S.song }).href;
    $(".vt-keys").innerHTML = HOW[S.board];
    if (!frameBox.style.height) frameBox.style.aspectRatio = B.ratio;
    $("[data-act=start]").textContent = S.running ? "Start again" : "Start it here";
  }
  // the frame as tall as the emulator's window-only view (same origin: its document), so nothing of it scrolls
  let fit = null;
  frame.addEventListener("load", () => {
    fit?.disconnect();
    let d;
    try { d = frame.contentDocument?.documentElement; } catch (_) { d = null; }
    if (!d || typeof ResizeObserver === "undefined") return;
    fit = new ResizeObserver(() => {
      const h = Math.ceil(d.scrollHeight);
      if (h > 100) { frameBox.style.aspectRatio = "auto"; frameBox.style.height = `${h + 2}px`; }   // (+ the border)
    });
    fit.observe(d);
    if (frame.contentDocument.body) fit.observe(frame.contentDocument.body);
  });
  function start() {
    S.running = true;
    frameBox.hidden = false;
    frameBox.style.height = "";
    frame.src = emulatorUrl(index, S.board, { song: S.song, embed: true }).href;
    tell(`Fetching fm1-dock and VARIA for the emulator…`);
    show();
    frame.focus();
  }
  root.addEventListener("click", (e) => {
    const t = e.target.closest("button");
    if (!t) return;
    if (t.dataset.board) { S.board = t.dataset.board; if (S.running) start(); else show(); }
    else if (t.dataset.song) { S.song = t.dataset.song === "1"; if (S.running) start(); else show(); }
    else if (t.dataset.act === "start") start();
  });
  // the emulator's news about the try-out (fm1-emu main.js tell(): same origin only)
  addEventListener("message", (e) => {
    const d = e.data;
    if (e.origin !== location.origin || e.source !== frame.contentWindow || !d || d.source !== "fm1-emu" || d.type !== "tryout") return;
    const text = typeof d.text === "string" ? d.text.slice(0, 300) : "";
    if (d.state === "loading") tell("Fetching fm1-dock and VARIA for the emulator…");
    else if (d.state === "booting") tell(`fm1-dock is starting with VARIA${S.song ? "; the song starts in a few seconds" : ""}…`);
    else if (d.state === "start") tell("Press Start on the emulator: your browser wants a click before a page plays sound.");
    else if (d.state === "playing") { tell(S.song ? "Playing Lift Off. Click the emulator, then use your keyboard (below)." : "VARIA is ready: click the emulator, then play.", "ok"); frame.focus(); }
    else if (d.state === "error") tell(`The emulator could not start it: ${text || "an error"}.`, "bad");
  });
  show();
}

function esc(s) {
  return String(s).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
}

if (typeof document !== "undefined") mount();
