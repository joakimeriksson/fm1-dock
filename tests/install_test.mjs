// SPDX-License-Identifier: GPL-3.0-only
// docs/install/fm1install.js on node: the package checks (on the real packages in DIR, from
// tools/site_packages.py), and the whole update against a fake FM-1 (after Felucca's web/test_web.mjs FakeFM1,
// by Leo Kuroshita, Hügelton Instruments, GPL-3.0).
//   node tests/install_test.mjs [DIR [TRYIT_DIR]]      (TRYIT_DIR: tools/tryit.py's OUT)
import { readFileSync, existsSync } from "node:fs";
import { checkPackage, packageDamage, logicalImage, productOf, installOn, entryFor, addModule, playTune, tuneSteps,
  inspectDevice, removeModule, packageEnd, backupPresets, restorePresets, deletePresets, importFile, removeAddons, addonsBelow,
  ROOM_TOP, boardOfModel, portsSeen } from "../docs/install/fm1install.js";
import { pack7, unpack7, Updater, sameKeyboard } from "../docs/install/fm1ota.js";
import { Dock, frame, parse, moduleInfo, crc32, CMD, hbkPack, hbkUnpack } from "../docs/dock.js";

let failed = 0;
const ok = (c, what) => { console.log(`${c ? "ok  " : "FAIL"} ${what}`); if (!c) failed++; };
const eq = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
const reject = (p) => p.then(() => null, (e) => e);

// ------------------------------------------------------------------ packages ---
const dir = process.argv[2];
if (dir && existsSync(`${dir}/index.json`)) {
  const index = JSON.parse(readFileSync(`${dir}/index.json`, "utf8"));
  const all = Object.entries(index.firmwares).flatMap(([id, e]) =>
    [[id, e], ...Object.entries(e.variants || {}).map(([model, v]) => [`${id} (${model})`, v])]);   // (the SMK-37's too)
  for (const [id, entry] of all) {
    const raw = new Uint8Array(readFileSync(`${dir}/${entry.file}`));
    const pkg = await checkPackage(raw, entry);
    ok(pkg.product === entry.product && pkg.image.length === raw.length - 20, `${id}: ${entry.file} passes, ${pkg.product}`);
    const bad = raw.slice();
    bad[raw.length - 4000] ^= 0x55;                        // a byte near the end (the update loader)
    ok(packageDamage(logicalImage(bad)) !== null, `${id}: a changed byte is caught (${packageDamage(logicalImage(bad))})`);
    const app = raw.slice();
    app[0x20000] ^= 0x01;                                  // one bit in the firmware's own file
    ok(packageDamage(logicalImage(app)) !== null, `${id}: one bit in the firmware is caught (${packageDamage(logicalImage(app))})`);
    const e = await reject(checkPackage(bad, entry));
    ok(e && e.code === "badpkg", `${id}: ... and refused (${e && e.message})`);
    const e2 = await reject(checkPackage(raw, { ...entry, product: "FM-1_999" }));
    ok(e2 && e2.code === "badpkg", `${id}: another identity than the list's is refused`);
  }
  // the Empty dock with its synths in the image's room (#201, docs/demo.js ?demo=empty): Standard names those below its end
  const std = index.firmwares["fm1-dock"];
  if (std && existsSync(`${dir}/${std.file}`)) {
    const { Device, SCENES } = await import("../docs/demo.js");
    const p = await checkPackage(new Uint8Array(readFileSync(`${dir}/${std.file}`)), std);
    const dev = new Device(SCENES.empty, p.image.length, std.version, std.product);
    const e = await reject(installOn(dev.access, p, "fm1-dock", async () => true, () => {}));
    // (the scene's add-ons lie in its order from the image's end up: those below Standard's end, at least the first
    // three, one more as Standard grows: 1.2.0's reaches FM-106)
    const order = SCENES.empty.added.map(([n]) => n);
    ok(e && e.code === "addons" && e.names.length >= 3 && e.names.join() === order.slice(0, e.names.length).join(),
      `the Empty dock's add-ons below Standard's end (${packageEnd(p.image).toString(16)}): named, nothing sent (${e && e.names})`);
  }
} else console.log("(no package dir: the package checks are skipped)");

// ------------------------------------------------------------------ the update ---
const HS = [0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7];
const UPGRADE = [0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7];

// an FM-1 on WebMIDI: identity, then "device asks, host answers" reads of the image; boots into the loader
// after step 1, into the new firmware (identity `product`) after step 2
class FakeFM1 {
  constructor(image, identity, product, loader = "ota-FM-1_900") {
    this.image = image; this.product = product; this.served = 0; this.bad = 0; this.sent = 0; this.upgrades = 0;
    this.loader = loader;                       // the update loader it boots into (the package's: ota-<model>_900)
    this.access = { inputs: new Map(), outputs: new Map() };
    this.boot(identity, identity.startsWith("ota-") ? "Felucca Update" : "Felucca");
  }
  boot(identity, name) {
    this.identity = identity; this.waiting = null; this.queue = [];
    for (const m of [this.access.inputs, this.access.outputs]) { for (const p of m.values()) p.state = "disconnected"; m.clear(); }
    const id = Math.random().toString(36).slice(2);
    this.input = { id: "i" + id, name, state: "connected", onmidimessage: null, open: async () => {} };
    this.output = { id: "o" + id, name, state: "connected", open: async () => {}, send: (d) => {
      if (this.output.state !== "connected") throw new Error("InvalidStateError");
      this.sent++;
      setTimeout(() => this.rx(Array.from(d)), 1);
    } };
    this.access.inputs.set(this.input.id, this.input);
    this.access.outputs.set(this.output.id, this.output);
  }
  tx(bytes) { const i = this.input; setTimeout(() => { if (i.state === "connected" && i.onmidimessage) i.onmidimessage({ data: Uint8Array.from(bytes) }); }, 1); }
  rx(d) {
    if (eq(d, HS)) {
      const t = [...new TextEncoder().encode(this.identity)];
      this.tx([0xF0, ...pack7([0, 0x59, 0x11, 0, 0, 0, ...t, ...new Array(28 - t.length).fill(0)]), 0xF7]);
    } else if (eq(d, UPGRADE)) {
      this.upgrades++;
      this.queue = this.identity.startsWith("ota-")
        ? [...Array.from({ length: Math.ceil(this.image.length / 512) }, (_, k) => [k * 512, Math.min(512, this.image.length - k * 512)]), [0xF0000000, 8]]
        : this.refuseAt ? [[0, 64], [0xF2000000, 8]]  // (fm1-dock's ota_keep_check: add-ons where the package goes)
        : [[0, 64], [0x40, 160], [0x1000, 512], [0xE0000000, 8]];
      this.next();
    } else if (this.waiting) {
      const u = unpack7(d.slice(1, -1));
      const [addr, len] = this.waiting;
      const got = u.slice(14, 14 + (addr >= 0xE0000000 ? 8 : len));
      const want = addr >= 0xE0000000 ? [...new TextEncoder().encode("success"), 0] : Array.from(this.image.subarray(addr, addr + len));
      if (!eq(got, want)) this.bad++;
      this.waiting = null;
      this.served++;
      if (addr === 0xE0000000) setTimeout(() => this.boot(this.loader, "Felucca Update"), 300);
      else if (addr === 0xF0000000) setTimeout(() => this.boot(this.product, "Felucca"), 300);
      else this.next();
    }
  }
  next() {
    const r = this.queue.shift();
    if (!r) return;
    this.waiting = r;
    const [addr, len] = r;
    const u = [0, 0x59, 0x30, 0, 0, 0, 0, addr & 0xFF, (addr >>> 8) & 0xFF, (addr >>> 16) & 0xFF, (addr >>> 24) & 0xFF, len & 0xFF, len >> 8, 0];
    let s = 0;
    for (let i = 6; i < 14; i++) s += u[i];
    u.push(~s & 0xFF);
    this.tx([0xF0, ...pack7(u), 0xF7]);
  }
}

const image = Uint8Array.from({ length: 0x2400 }, (_, i) => (i * 7) & 0xFF);
const pkg = { product: "FM-1_922", image };
const yes = async () => true, no = async () => false;

{
  const dev = new FakeFM1(image, "FM-1_921", "FM-1_922");
  const steps = [];
  const got = await installOn(dev.access, pkg, "FM-1 SID", yes, (k) => steps.push(k));
  ok(got === "FM-1_922" && dev.bad === 0 && steps.includes("write") && steps.at(-1) === "done",
    `install over a running firmware: check, loader, write, back as FM-1_922 (${dev.served} reads, all correct)`);
}
{
  const dev = new FakeFM1(image, "FM-1_921", "FM-1_922");
  const got = await installOn(dev.access, pkg, "FM-1 SID", no, () => {});
  ok(got === null && dev.upgrades === 0, "Cancel at the question: no update command is sent");
}
{
  const dev = new FakeFM1(image, "ota-FM-1_900", "FM-1_922");
  const got = await installOn(dev.access, pkg, "FM-1 SID", yes, () => {});
  ok(got === "FM-1_922" && dev.bad === 0, "an FM-1 left in update mode (ota-FM-1_900): the write is finished");
}
{
  const dev = new FakeFM1(image, "ota-FM-1_015", "FM-1_922");
  const e = await reject(installOn(dev.access, pkg, "FM-1 SID", yes, () => {}));
  ok(e && e.code === "foreign" && dev.upgrades === 0, "M-VAVE's update mode (ota-FM-1_015): refused, nothing sent");
}
{
  const dev = new FakeFM1(image, "FM-1_921", "FM-1_956");
  const e = await reject(installOn(dev.access, pkg, "FM-1 SID", yes, () => {}));
  ok(e && e.code === "mismatch", "back with another identity than the package's: reported (mismatch)");
}
{
  const e = await reject(installOn({ inputs: new Map(), outputs: new Map() }, pkg, "FM-1 SID", yes, () => {}));
  ok(e && e.code === "notfound", "no FM-1: notfound");
}
{
  const dev = new FakeFM1(image, "XY-9_100", "FM-1_922");
  const e = await reject(installOn(dev.access, pkg, "FM-1 SID", yes, () => {}));
  ok(e && e.code === "model", "another device than an FM-1: refused (model)");
}
ok(productOf(new Uint8Array(0x400).fill(0x7D)) === "", "productOf: no marker bytes, no identity");
{
  const dev = new FakeFM1(image, "FM-1_921", "FM-1_922");
  dev.refuseAt = true;
  const e = await reject(installOn(dev.access, pkg, "fm1-dock", yes, () => {}));
  ok(e && e.code === "addonsnodock" && dev.upgrades === 1 && dev.served <= 2,
    "the FM-1 refuses the package (add-ons where it goes, its read of 0xF2000000), fm1-dock not answering (the USB rescue): addonsnodock");
}

// ------------------------------------------------------------------ the SMK-37 ---
const smkPkg = { product: "SMK-37 Pro_921", image };
{
  const dev = new FakeFM1(image, "SMK-37 Pro_016", "SMK-37 Pro_921", "ota-SMK-37 Pro_900");
  const got = await installOn(dev.access, smkPkg, "fm1-dock", yes, () => {});
  ok(got === "SMK-37 Pro_921" && dev.bad === 0, "SMK-37 Pro (stock): its package installs, through ota-SMK-37 Pro_900");
}
{
  const dev = new FakeFM1(image, "STARRYKEY-37 PLAY_016", "SMK-37 Pro_921", "ota-SMK-37 Pro_900");
  const got = await installOn(dev.access, smkPkg, "fm1-dock", yes, () => {});
  ok(got === "SMK-37 Pro_921", "Starrykey 37 Play: the SMK-37 Pro's package (the same keyboard)");
}
{
  const dev = new FakeFM1(image, "SMK-37 Pro_016", "FM-1_921");
  const e = await reject(installOn(dev.access, { product: "FM-1_921", image }, "fm1-dock", yes, () => {}));
  ok(e && e.code === "model" && dev.upgrades === 0, "an FM-1 package on an SMK-37: refused, nothing sent");
}
{
  const dev = new FakeFM1(image, "FM-1_921", "SMK-37 Pro_921");
  const e = await reject(installOn(dev.access, smkPkg, "fm1-dock", yes, () => {}));
  ok(e && e.code === "model" && dev.upgrades === 0, "an SMK-37 package on an FM-1: refused, nothing sent");
}
{
  const dev = new FakeFM1(image, "ota-SMK-37 Elite_900", "FM-1_921");
  const e = await reject(installOn(dev.access, { product: "FM-1_921", image }, "fm1-dock", yes, () => {}));
  ok(e && dev.upgrades === 0 && dev.served === 0, "an SMK-37 in update mode, an FM-1 package: nothing written");
}
{
  const dev = new FakeFM1(image, "ota-SMK-37 Pro_900", "SMK-37 Pro_921");
  const done = await new Updater(dev.access).resume(image, () => {});
  ok(done === false && dev.upgrades === 0, "resume without the package's identity: nothing written");
}
ok(sameKeyboard("ota-SMK-37 Elite", "SMK-37 Pro") && !sameKeyboard("FM-1", "SMK-37 Pro") && sameKeyboard("MKE-P37", "STARRYKEY-37 PLAY"),
  "sameKeyboard: the SMK-37 family is one keyboard, never with the FM-1");
{
  const entry = { file: "fm1-dock-0.7.fwsc", product: "FM-1_921", variants: {
    "SMK-37 Pro": { file: "fm1-dock-0.7-smk37.fwsc", product: "SMK-37 Pro_921" },
    "SMK-37 Elite": { file: "fm1-dock-0.7-smk37-elite.fwsc", product: "SMK-37 Elite_921" } } };
  const pick = async (identity, e = entry) => (await entryFor(new FakeFM1(image, identity, "").access, e)).file;
  ok(await pick("FM-1_921") === "fm1-dock-0.7.fwsc", "the package for an FM-1: the FM-1's");
  ok(await pick("SMK-37 Elite_016") === "fm1-dock-0.7-smk37-elite.fwsc", "for an SMK-37 Elite: the Elite's");
  ok(await pick("STARRYKEY-37 PLAY_016") === "fm1-dock-0.7-smk37.fwsc", "for a Starrykey 37 Play: the SMK-37 Pro's");
  ok(await pick("ota-SMK-37 Pro_900") === "fm1-dock-0.7-smk37.fwsc", "for an SMK-37 Pro in update mode: its own");
  const e = await reject(pick("MKE-P37_016"));
  ok(e && e.code === "nosmk", "an MKE-P37 with no package of its own on the site: refused (nosmk)");
  const e2 = await reject(pick("SMK-37 Pro_016", { file: "fm1-sid-0.3.fwsc", product: "FM-1_922" }));
  ok(e2 && e2.code === "nosmk", "an SMK-37 and a firmware without SMK-37 packages: refused (nosmk)");
}

// ------------------------------------------------------------------ a module into fm1-dock ---
// an FM-1 running fm1-dock (firmware/src/dock.c's deploys, as docs/dock.js speaks them), on WebMIDI
class FakeDock {
  // info: INFO's answer: null none (fm1-dock 0.8 and before: silent here), "bad" a bad-message reply (as dock.c's
  // default), else the record (dock.c info_fill)
  constructor({ abi = 2, modules = ["SINE", "CS-1"], name = "Felucca", cur = 0, refuse = 0, largest = 400000, info = null, at = {}, banks = null, fx = 0, effects = [] } = {}) {
    this.fx = fx; this.effects = effects;      // fx: the effects' ABI in HELLO (0: an fm1-dock before them); effects: those added
    // banks: null an fm1-dock before the bank commands (bad message), else its 9 slots: { name, idx, data } or null
    this.banks = banks && Array.from({ length: 9 }, (_, i) => banks[i] || null);
    this.largest = largest; this.info = info; this.at = at;   // at: a module's XIP address in LIST (0: none)
    this.abi = abi; this.mods = modules; this.got = null; this.committed = null; this.frames = 0;
    this.cur = cur; this.refuse = refuse; this.tune = null; this.played = null;
    const listeners = new Set();
    this.input = { name, state: "connected", addEventListener: (_, f) => listeners.add(f), removeEventListener: (_, f) => listeners.delete(f) };
    this.output = { name, state: "connected", send: (f) => { this.frames++; setTimeout(() => this.rx(f), 0); } };
    this.reply = (cmd, seq, d) => { const m = frame(cmd | 0x40, seq, Uint8Array.from(d)); setTimeout(() => listeners.forEach((f) => f({ data: m })), 0); };
    const map = (p) => ({ forEach: (fn) => fn(p), values: () => [p].values() });
    this.logText = "10 fm1-dock 0.6 boot, reset 00000001\n20 started SINE\n30 fm1-dock 0.7 boot, reset 00000001\n";
    this.access = { inputs: map(this.input), outputs: map(this.output) };
  }
  rx(f) {
    const r = parse(Uint8Array.from(f));
    if (!r) return;                             // (not fm1-dock's frame: the updater's handshake, unanswered here)
    const d = r.d;
    const u32 = (v) => [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255];
    if (r.cmd === CMD.HELLO) this.reply(r.cmd, r.seq, [0, 1, this.abi, this.mods.length, this.cur, 0, this.fx, 0, ...u32(this.largest), ...u32(500000), ...u32(300000), ...new Array(16).fill(0), ...u32(this.logText.length), ...new Array(4).fill(0)]);
    else if (r.cmd === CMD.INFO && this.info === "bad") this.reply(r.cmd, r.seq, [10]);
    else if (r.cmd === CMD.INFO && this.info) {
      const b = new Array(88).fill(0), str = (o, s) => [...new TextEncoder().encode(s)].forEach((c, k) => { b[o + k] = c; });
      b.splice(1, 11, 1, 1, 3, 1, 1, 0x11, 0x22, 0x33, 0x44, 0x55, 0xC6);
      [[12, 0xEB6014], [16, this.largest + 4096], [20, this.largest], [24, 0x44000], [28, 9000], [32, 360]].forEach(([o, v]) => b.splice(o, 4, ...u32(v)));
      str(36, "AC791N"); str(44, this.info.version); str(60, this.info.build); str(72, "SMK-37 Pro");
      this.reply(r.cmd, r.seq, b);
    } else if (r.cmd === CMD.LIST) {
      this.mods.forEach((n, i) => this.reply(r.cmd, r.seq, [0, i, 0, 2, ...u32(1), ...u32(1000), ...u32(this.at[n] || 0), ...new TextEncoder().encode(n.padEnd(24, "\0"))]));
      this.effects.forEach((n, i) => this.reply(r.cmd, r.seq, [0, 0x80 | i, 0, 4, ...u32(1), ...u32(800), ...u32(0x02092000), ...new TextEncoder().encode(n.padEnd(24, "\0"))]));
      this.reply(r.cmd, r.seq, [0, 0xff]);
    } else if (r.cmd === CMD.BEGIN) {
      const len = d[0] | (d[1] << 8) | (d[2] << 16) | (d[3] << 24);
      this.got = new Uint8Array(len); this.crc = (d[4] | (d[5] << 8) | (d[6] << 16) | (d[7] << 24)) >>> 0;
      this.reply(r.cmd, r.seq, [0]);
    } else if (r.cmd === CMD.DATA) {
      const off = d[0] | (d[1] << 8) | (d[2] << 16) | (d[3] << 24);
      this.got.set(d.subarray(4), off);
      this.reply(r.cmd, r.seq, [0]);
    } else if (r.cmd === CMD.SELECT) {
      const name = new TextDecoder().decode(d.subarray(0, 24)).split("\0")[0];
      const i = this.mods.indexOf(name);
      if (i >= 0) this.cur = i;
      this.reply(r.cmd, r.seq, [i >= 0 ? 0 : 9]);
    } else if (r.cmd === CMD.MODULE) {
      const rd = (o) => (d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (d[o + 3] << 24)) >>> 0;
      if (this.mods[this.cur] === "FM6") {        // a file of its own (importFile): kept, or what refuse says at the end
        if (d[0] === 0x42) this.file = new Uint8Array(rd(1));
        else if (d[0] === 0x44) this.file.set(d.subarray(5), rd(1));
        else { this.ends = (this.ends || 0) + 1; this.reply(r.cmd, r.seq, this.refuse ? [11, this.refuse] : [0]); return; }
        this.reply(r.cmd, r.seq, [0]);
        return;
      }
      if (this.mods[this.cur] !== "FM-1 SID") { this.reply(r.cmd, r.seq, [9]); return; }
      if (this.refuse) { this.reply(r.cmd, r.seq, [11, this.refuse]); return; }
      if (d[0] === 0x42) this.tune = { bytes: new Uint8Array(rd(1)), song: rd(5) };
      else if (d[0] === 0x44) this.tune.bytes.set(d.subarray(5), rd(1));
      else if (d[0] === 0x45) this.played = this.tune;
      this.reply(r.cmd, r.seq, [0]);
    } else if (r.cmd >= CMD.BANKS && r.cmd <= CMD.BANK_ERASE) {
      const rd = (o) => (d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (d[o + 3] << 24)) >>> 0;
      const key = (b) => (crc32(new TextEncoder().encode(b.name)) ^ (b.idx ? 0x5B000000 | b.idx : 0)) >>> 0;
      const str = (o) => new TextDecoder().decode(d.subarray(o, o + 24)).split("\0")[0];
      if (!this.banks) this.reply(r.cmd, r.seq, [10]);
      else if (r.cmd === CMD.BANKS) {
        this.banks.forEach((b, i) => b && this.reply(r.cmd, r.seq, [0, i, this.mods.includes(b.name) ? this.mods.indexOf(b.name) : 0xff, 0,
          ...u32(key(b)), ...u32(b.data.length), ...u32(crc32(b.data)), ...u32(b.idx), ...new TextEncoder().encode(b.name.padEnd(24, "\0"))]));
        this.reply(r.cmd, r.seq, [0, 0xff, 9, this.banks.filter((b) => !b || !this.mods.includes(b.name)).length]);
      } else if (r.cmd === CMD.BANK_READ) {
        const b = this.banks[d[0]], from = rd(4);
        this.reply(r.cmd, r.seq, b && from < b.data.length ? [0, d[0], 0, 0, ...u32(from), ...b.data.subarray(from, from + 240)] : [9]);
      } else if (r.cmd === CMD.BANK_WRITE) {
        if (d[0] === 0x42) {
          this.bw = this.mods.includes(str(12)) ? { name: str(12), idx: d[2] | d[3] << 8, data: new Uint8Array(rd(4)), crc: rd(8) } : null;
          this.reply(r.cmd, r.seq, [this.bw ? 0 : 9, 0x42]);
        } else if (d[0] === 0x44) {
          this.bw.data.set(d.subarray(8), rd(4));
          this.reply(r.cmd, r.seq, [0, 0x44, 0, 0, ...u32(rd(4))]);
        } else {
          const b = this.bw;
          let i = this.banks.findIndex((x) => x && x.name === b.name && x.idx === b.idx);
          if (i < 0) i = this.banks.findIndex((x) => !x);
          if (crc32(b.data) !== b.crc) this.reply(r.cmd, r.seq, [1, 0x45]);
          else if (i < 0) this.reply(r.cmd, r.seq, [4, 0x45]);
          else { this.banks[i] = { name: b.name, idx: b.idx, data: b.data }; this.reply(r.cmd, r.seq, [0, 0x45]); }
        }
      } else {
        const b = this.banks[d[0]];
        if (b && key(b) === rd(4)) this.banks[d[0]] = null;
        this.reply(r.cmd, r.seq, [b && key(b) === rd(4) ? 0 : 9]);
      }
    } else if (r.cmd === CMD.LOG) {
      const from = d[0] | (d[1] << 8) | (d[2] << 16) | (d[3] << 24), w = this.logText.length;
      const chunk = [...new TextEncoder().encode(this.logText.slice(from, from + 180))];
      this.reply(r.cmd, r.seq, [0, 0, 0, 0, ...u32(w), ...u32(from), ...chunk]);
    } else if (r.cmd === CMD.DELETE) {
      const name = new TextDecoder().decode(d.subarray(0, 24)).split("\0")[0];
      const i = this.mods.includes(name) || this.effects.includes(name) ? 0 : -1;
      if (i >= 0) { this.mods = this.mods.filter((m) => m !== name); this.effects = this.effects.filter((m) => m !== name); this.deleted = name; }
      this.reply(r.cmd, r.seq, [i >= 0 ? 0 : 9]);
    } else if (r.cmd === CMD.COMMIT) {
      const good = crc32(this.got) === this.crc;
      if (good) this.committed = this.got;
      this.reply(r.cmd, r.seq, [good ? 0 : 1, 0, 0, 0, ...u32(0x96000)]);
    }
  }
}

if (dir && existsSync(`${dir}/index.json`)) {
  const index = JSON.parse(readFileSync(`${dir}/index.json`, "utf8"));
  for (const [id, entry] of Object.entries(index.modules || {})) {
    const blob = new Uint8Array(readFileSync(`${dir}/${entry.file}`));
    const mod = { blob, info: moduleInfo(blob) };
    ok(mod.info.name === entry.name && mod.info.abi === entry.abi, `${id}: ${entry.file} is the module ${entry.name}, ABI ${entry.abi}`);
    const fx = mod.info.fx ? 1 : 0;             // (an effect: the dock has effects, and lists it as one)
    const dev = new FakeDock({ fx });
    const asked = [];
    const got = await addModule(dev.access, mod, async (q) => { asked.push(q); return true; }, () => {});
    ok(got === entry.name && dev.committed && eq(Array.from(dev.committed), Array.from(blob)),
      `${id}: added to fm1-dock, every byte as in the file (${dev.frames} frames; asked "${asked[0]}")`);
    const dev2 = new FakeDock(fx ? { fx, effects: [entry.name] } : { modules: ["SINE", entry.name] });
    const asked2 = [];
    await addModule(dev2.access, mod, async (q) => { asked2.push(q); return true; }, () => {});
    ok(/^Update/.test(asked2[0]), `${id}: already there: asks to update it`);
    const dev3 = new FakeDock({ fx });
    ok(await addModule(dev3.access, mod, no, () => {}) === null && !dev3.got, `${id}: Cancel: nothing sent after the question`);
    const e = await reject(addModule(new FakeDock({ abi: 1, fx }).access, mod, yes, () => {}));
    ok(e && e.code === "abi", `${id}: an fm1-dock of another ABI: refused`);
    const dev4 = new FakeDock({ modules: ["SINE"], fx, largest: blob.length - 1 }), asked4 = [];
    const e4 = await reject(addModule(dev4.access, mod, async (q) => { asked4.push(q); return true; }, () => {}));
    ok(e4 && e4.code === "space" && !asked4.length && !dev4.got, `${id}: no room in fm1-dock: said so, nothing sent ("${e4 && e4.message}")`);
  }
}
// ------------------------------------------------------------------ fm1-dock's add-ons in the image's room ---
// an FM-1 running fm1-dock, both its updater (FakeFM1) and its deploys (FakeDock) on one port pair
function withDock(fm1, dock) {
  const send = fm1.output.send, ls = new Set();
  fm1.output.send = (d) => { if (d[1] === 0x7D) dock.rx(Uint8Array.from(d)); else send(d); };
  fm1.input.addEventListener = (_, f) => ls.add(f);
  fm1.input.removeEventListener = (_, f) => ls.delete(f);
  dock.reply = (cmd, seq, d) => { const m = frame(cmd | 0x40, seq, Uint8Array.from(d)); setTimeout(() => ls.forEach((f) => f({ data: m })), 0); };
  return fm1.access;
}
{
  const XIP = (off) => 0x02000000 + off - 0x4000;
  const dev = new FakeFM1(image, "FM-1_921", "FM-1_922");
  const access = withDock(dev, new FakeDock({ modules: ["SINE", "B3 ORGAN", "PROPHET"], at: { "B3 ORGAN": XIP(0x96000), PROPHET: XIP(0x40000) } }));
  const e = await reject(installOn(access, pkg, "fm1-dock", yes, () => {}));
  ok(e && e.code === "addons" && e.message === "PROPHET." && dev.upgrades === 0,
    `an add-on in the image's room where the package goes: refused before anything is sent (${e && e.message})`);
  ok(e && e.names && e.names.join() === "PROPHET" && e.board === "fm1", "... its names, for the page's Remove them and install");
  {   // the FM-1 refuses what the page let through (its check takes all of the image's room): every add-on there is named
    const d3 = new FakeFM1(image, "FM-1_921", "FM-1_922");
    const fd = new FakeDock({ modules: ["SINE", "B3 ORGAN", "FM6"], at: { "B3 ORGAN": XIP(0x96000) } });
    const a3 = withDock(d3, fd);
    d3.refuseAt = true;
    const rx = d3.rx.bind(d3);
    d3.rx = (d) => { if (eq(d, UPGRADE)) fd.at = { "B3 ORGAN": XIP(0x96000), FM6: XIP(0x80000) }; rx(d); };
    const e3 = await reject(installOn(a3, pkg, "fm1-dock", yes, () => {}));
    ok(e3 && e3.code === "addons" && e3.names && e3.names.join() === "FM6" && d3.upgrades === 1 && d3.served <= 2,
      `the FM-1 refuses it itself: the add-ons in all of its image's room are named (${e3 && e3.code} ${e3 && e3.names})`);
    fd.at = { "B3 ORGAN": XIP(0x96000) };
    const d4 = new FakeFM1(image, "FM-1_921", "FM-1_922");
    const a4 = withDock(d4, fd);
    d4.refuseAt = true;
    const e4 = await reject(installOn(a4, pkg, "fm1-dock", yes, () => {}));
    ok(e4 && e4.code === "addonshidden", "the FM-1 refuses it, fm1-dock lists nothing in the way: addonshidden (a damaged one)");
  }
  const dev2 = new FakeFM1(image, "FM-1_921", "FM-1_922");
  const access2 = withDock(dev2, new FakeDock({ modules: ["SINE", "B3 ORGAN"], at: { "B3 ORGAN": XIP(0x96000) } }));
  const got = await installOn(access2, pkg, "fm1-dock", yes, () => {});
  ok(got === "FM-1_922" && dev2.bad === 0, "add-ons in the plain area only (0.9 and before): installed as before");
}
for (const [f, want] of (process.env.FM1_ROOM_PKGS || "").split(",").filter(Boolean).map((x) => x.split("="))) {
  const end = packageEnd(logicalImage(new Uint8Array(readFileSync(f))));
  ok(end === Number(want), `${f}: its end ${end.toString(16)} (the loader's: ${Number(want).toString(16)})`);
}

// ------------------------------------------------------------------ a tune to FM-1 SID ---
{
  const tune = Uint8Array.from({ length: 4700 }, (_, i) => (i * 13) & 0xFF);
  tune.set([0x50, 0x53, 0x49, 0x44]);                    // "PSID"
  const dev = new FakeDock({ modules: ["SINE", "CS-1", "FM-1 SID"], cur: 2 });
  const how = await playTune(dev.access, tune, 7);
  ok(how === "playing" && dev.played && eq(Array.from(dev.played.bytes), Array.from(tune)) && dev.played.song === 7,
    `a tune to FM-1 SID playing: every byte, song 7 (${dev.frames} frames)`);
  const dev2 = new FakeDock({ modules: ["SINE", "CS-1", "FM-1 SID"], cur: 1 });
  const how2 = await playTune(dev2.access, tune, 0);
  ok(how2 === "switched" && dev2.cur === 2 && dev2.played, "CS-1 playing: switched to FM-1 SID, then the tune");
  const e = await reject(playTune(new FakeDock().access, tune, 0));
  ok(e && e.code === "nosid", "no FM-1 SID in the fm1-dock: nosid (add it first)");
  const e2 = await reject(playTune(new FakeDock({ modules: ["FM-1 SID"], refuse: 2 }).access, tune, 0));
  ok(e2 && e2.code === "refused" && /GoatTracker editor/.test(e2.message), `the GoatTracker editor open: "${e2 && e2.message}"`);
  const sidweb = process.env.FM1_SID_WEB;                 // fm1-sid's web/: the same payloads as its page sends
  if (sidweb && existsSync(`${sidweb}/fm1link.js`)) {
    const theirs = (await import(`${sidweb}/fm1link.js`)).tuneSteps(tune, 7), ours = tuneSteps(tune, 7);
    ok(theirs.length === ours.length && theirs.every((x, i) => eq(Array.from(x), Array.from(ours[i]))), "tuneSteps: the same bytes as FM-1 SID's page sends");
  }
}
{
  const blob = new Uint8Array(100);
  const e = await reject(addModule({ inputs: { forEach() {} }, outputs: { forEach() {} } }, { blob, info: { abi: 2, name: "X" } }, yes, () => {}));
  ok(e && e.code === "nodock", "no FM-1 running fm1-dock: nodock");
}

// ------------------------------------------------------------------ effects (add-ons of another kind) ---
{
  const blob = new Uint8Array(900);
  const fxmod = { blob, info: { abi: 2, name: "CHORUS", fx: true } };
  const e = await reject(addModule(new FakeDock({ modules: ["SINE", "CS-1"] }).access, fxmod, yes, () => {}));
  ok(e && e.code === "nofx", "an effect to an fm1-dock before effects: refused (nofx), nothing sent");
  const dev = new FakeDock({ modules: ["SINE", "CS-1"], fx: 1, effects: ["DELAY"] });
  const seen = await inspectDevice(dev.access);
  const fx = seen.dock.modules.find((m) => m.name === "DELAY");
  ok(seen.dock.hello.fx === 1 && fx && fx.kind === "effect" && fx.index === 0x80 && seen.dock.modules.length === 3,
    "inspectDevice: an added effect is in the list, as an effect, after the synths");
  ok(await removeModule(dev.access, "DELAY", yes) === "done" && dev.deleted === "DELAY" && !dev.effects.length, "removeModule: an effect is removed as a synth is");
}

// ------------------------------------------------------------------ a synth's own file (FM6: DX7 SysEx) ---
{
  const syx = Uint8Array.from({ length: 4104 }, (_, i) => (i === 0 ? 0xf0 : i === 4103 ? 0xf7 : i & 127));
  const dev = new FakeDock({ modules: ["SINE", "FM6"], cur: 1 });
  ok(await importFile(dev.access, "FM6", syx, no) === null && !dev.file, "importFile: Cancel at the question: nothing sent");
  ok(await importFile(dev.access, "FM6", syx, yes) === "kept" && eq(Array.from(dev.file), Array.from(syx)) && dev.ends === 1,
    "importFile: the file's bytes to the synth as they are, the end asked once");
  const full = await importFile(new FakeDock({ modules: ["SINE", "FM6"], cur: 1, refuse: 6 }).access, "FM6", syx, yes);
  ok(full === "notkept", "importFile: the synth plays it but could not keep it (6): said, not an error");
  const e1 = await reject(importFile(new FakeDock({ modules: ["SINE", "FM6"], cur: 1, refuse: 2 }).access, "FM6", syx, yes));
  ok(e1 && e1.code === "import" && /no sound of its kind/.test(e1.message), "importFile: a file without its sounds: the reason in words");
  const e2 = await reject(importFile(dev.access, "FM6", Uint8Array.of(0x4d, 0x54), yes));
  ok(e2 && e2.code === "import", "importFile: not a SysEx file: refused before the device is asked");
  const e3 = await reject(importFile(new FakeDock({ modules: ["SINE"] }).access, "FM6", syx, yes));
  ok(e3 && e3.code === "notadded", "importFile: the synth is not on the device: notadded");
  const old = new FakeDock({ modules: ["SINE", "FM6"], cur: 1 });
  const orx = old.rx.bind(old);
  old.rx = (f) => { orx(f); const r = parse(Uint8Array.from(f)); if (r && r.cmd === CMD.MODULE && r.d[0] === 0x45) old.logText += "900 fm6: voices not kept, no flash bank free\n"; };
  ok(await importFile(old.access, "FM6", syx, yes) === "notkept", "importFile: an older FM6 answers done, its log says not kept: not kept");
  const big = await reject(importFile(dev.access, "FM6", new Uint8Array(70000).fill(0xf0), yes));
  ok(big && big.code === "import" && /too big/.test(big.message), "importFile: a file bigger than any synth takes: refused before the device is asked");
  const sw = new FakeDock({ modules: ["SINE", "FM6"], cur: 0 });
  ok(await importFile(sw.access, "FM6", syx, yes) === "kept" && sw.cur === 1, "importFile: another synth plays: switched to it first");
}

// ------------------------------------------------------------------ COMMIT's answer lost ---
{
  const b = new Uint8Array(100), w = (o, v) => [0, 8, 16, 24].forEach((s, i) => { b[o + i] = (v >>> s) & 255; });
  w(0, 0x52425248); w(4, 2); [..."LOSTMOD"].forEach((c, i) => { b[12 + i] = c.charCodeAt(0); }); w(36, 1); w(40, 900); w(44, 100);
  for (const there of [true, false]) {
    const dev = new FakeDock({ modules: ["SINE", "LOSTMOD"] });   // (an older copy of it there)
    dev.logText += "800 deploy: done\n";            // (and that one's deploy in the log)
    const rx = dev.rx.bind(dev);
    dev.rx = (f) => { const r = parse(Uint8Array.from(f)); if (r && r.cmd === CMD.COMMIT) { dev.logText += there ? "900 deploy: done\n" : "900 deploy failed 00000004\n"; } else rx(f); };
    const dock = new Dock(dev.input, dev.output);
    dock.commitWait = 50;
    const r = await dock.deploy(b).catch((e) => e);
    ok(there ? r.info && r.info.name === "LOSTMOD" : r instanceof Error, there ? "deploy: COMMIT's answer lost, the log says done: done"
      : "deploy: no answer and the log says failed: an error, though an older copy is there");
    dock.close();
  }
}

// ------------------------------------------------------------------ the presets (the banks) ---
{
  const bytes = (n, k) => Uint8Array.from({ length: n }, (_, i) => (i * 7 + k) & 255);
  const a = new FakeDock({ modules: ["SINE", "CS-1", "FM-106"], banks: [{ name: "CS-1", idx: 0, data: bytes(4096, 1) },
    { name: "FM-106", idx: 1, data: bytes(8176, 2) }, { name: "FM-106", idx: 2, data: bytes(300, 3) }, { name: "GONE", idx: 0, data: bytes(64, 4) }] });
  const seen = await inspectDevice(a.access);
  ok(seen.dock.banks && seen.dock.banks.banks.length === 4 && seen.dock.banks.slots === 9 && seen.dock.banks.banks[3].name === null
    && seen.dock.banks.banks[1].name === "FM-106" && seen.dock.banks.banks[1].idx === 1,
    "inspectDevice: the banks in use, each its synth's (one of a synth that is not on the device)");
  const all = await backupPresets(a.access);
  const ent = hbkUnpack(all.bytes);
  ok(all.banks === 3 && all.left === 1 && eq(all.names, ["CS-1", "FM-106"]) && ent.length === 3 && ent[1].name === "FM-106" && ent[1].idx === 1
    && eq(Array.from(ent[1].data), Array.from(bytes(8176, 2))) && ent[0].version === 1,
    "backupPresets: every synth's banks in a .hbk, their bytes as the device has them; the orphan left out and counted");
  const one = await backupPresets(a.access, "CS-1");
  ok(one.banks === 1 && hbkUnpack(one.bytes)[0].name === "CS-1", "backupPresets of one synth: only its banks");

  // onto another unit: FM-106 there has other banks (idx 1 and 3), CS-1 is not there
  const b = new FakeDock({ modules: ["SINE", "FM-106"], banks: [{ name: "FM-106", idx: 1, data: bytes(100, 9) }, { name: "FM-106", idx: 3, data: bytes(100, 8) }] });
  ok(await restorePresets(b.access, all.bytes, no) === null && b.banks[0].data.length === 100, "restorePresets: Cancel at the question: nothing written");
  const r = await restorePresets(b.access, all.bytes, yes);
  const got = b.banks.filter(Boolean).map((x) => `${x.name}/${x.idx}/${x.data.length}`).sort();
  ok(r && r.banks === 2 && eq(r.names, ["FM-106"]) && eq(r.missing, ["CS-1"]) && eq(got, ["FM-106/1/8176", "FM-106/2/300"])
    && eq(Array.from(b.banks.find((x) => x && x.idx === 1).data), Array.from(bytes(8176, 2))),
    "restorePresets: the file's banks in place of the synth's own (a bank the file has not is gone); the synth that is not there named");
  const e1 = await reject(restorePresets(new FakeDock({ modules: ["SINE"], banks: [] }).access, one.bytes, yes));
  ok(e1 && e1.code === "nosynth", "restorePresets with none of the file's synths on the device: nosynth");
  const e2 = await reject(restorePresets(b.access, all.bytes.subarray(0, 500), yes));
  ok(e2 && e2.code === "badhbk", "restorePresets of a file cut short: badhbk, before the device is asked");
  const full = new FakeDock({ modules: ["SINE", "CS-1", "FM-106"], banks: Array.from({ length: 9 }, (_, i) => ({ name: "FM-106", idx: i + 1, data: bytes(10, i) })) });
  const e3 = await reject(restorePresets(full.access, one.bytes, yes));
  ok(e3 && e3.code === "bank" && /no bank free/.test(e3.message), "restorePresets with no bank free: said so");

  ok(await deletePresets(a.access, "FM-106", no) === null && a.banks.filter(Boolean).length === 4, "deletePresets: Cancel: nothing deleted");
  ok(await deletePresets(a.access, "FM-106", yes) === 2 && a.banks.filter(Boolean).map((x) => x.name).join() === "CS-1,GONE", "deletePresets: the synth's banks given back");
  ok(await deletePresets(a.access, null, yes) === 1 && a.banks.filter(Boolean).map((x) => x.name).join() === "CS-1", "deletePresets of the orphans: only those");
  const old = new FakeDock({ modules: ["SINE", "CS-1"] });
  const e4 = await reject(backupPresets(old.access));
  ok(e4 && e4.code === "nobanks" && (await inspectDevice(old.access)).dock.banks === null, "an fm1-dock before the bank commands: nobanks, and inspectDevice's banks null");
}

// ------------------------------------------------------------------ the catalog on fm1-dock's page ---
{
  const dev = new FakeDock({ modules: ["SINE", "FM-1 SID"] });
  const got = await inspectDevice(dev.access);
  ok(got.dock && got.dock.version === "0.7" && got.dock.modules.length === 2 && got.dock.hello.largest === 400000 && !got.ota,
    `inspectDevice: fm1-dock's HELLO, its modules, its version from the log's last boot line (${got.dock && got.dock.version})`);
  const frames = dev.frames;
  ok(await removeModule(dev.access, "FM-1 SID", no) === null && dev.mods.includes("FM-1 SID") && dev.frames > frames,
    "removeModule: Cancel at the question: nothing removed");
  ok(await removeModule(dev.access, "FM-1 SID", yes) === "done" && dev.deleted === "FM-1 SID" && !dev.mods.includes("FM-1 SID"),
    "removeModule: DELETE, the module is gone");
  const e = await reject(removeModule(dev.access, "CS-1", yes));
  ok(e && e.code === "notadded", "removeModule: a name fm1-dock has not added: refused, nothing sent");
  {
    const many = new FakeDock({ modules: ["SINE", "CS-1", "FM6", "MINIMOOG"], at: { "CS-1": 0x02020000, FM6: 0x02030000, MINIMOOG: 0x02040000 } });
    const seen = [];
    const left = await removeAddons(many.access, ["CS-1", "MINIMOOG", "NOT-THERE"], (i, of, n) => seen.push(`${i}/${of} ${n}`));
    ok(left.length === 0 && many.mods.join() === "SINE,FM6" && seen.join() === "0/2 CS-1,1/2 MINIMOOG,2/2 ",
      `removeAddons: each named add-on DELETEd, one not there skipped, none left (${seen.join("; ")})`);
    const sel = addonsBelow([{ name: "A", kind: "deployed", at: 0x02000000 + 0x60000 - 0x4000 }, { name: "B", kind: "deployed", at: 0x02000000 + 0x96000 - 0x4000 },
      { name: "C", kind: "image", at: 0x02000000 + 0x30000 }, { name: "D", kind: "pack", at: 0x02000000 + 0x20000 - 0x4000 }], ROOM_TOP.fm1).map((m) => m.name);
    ok(sel.join() === "A,D", `addonsBelow: the added ones in the image's room (any kind), not the plain area's nor the image's own (${sel})`);
    ok(boardOfModel("ota-SMK-37 Elite") === "smk37" && boardOfModel("FM-1") === "fm1" && ROOM_TOP.smk37 === 0x70000, "boardOfModel and ROOM_TOP");
  }
  const v = await inspectDevice(new FakeDock().access, { log: false });
  ok(v.dock && v.dock.version === null, "inspectDevice { log: false }: no log read");
  ok(got.dock.info === null, "inspectDevice: an fm1-dock that does not answer INFO (0.8 and before): no info, the log's version");
  const bad = await inspectDevice(new FakeDock({ info: "bad" }).access);
  ok(bad.dock && bad.dock.info === null && bad.dock.version === "0.7", "inspectDevice: INFO answered bad message: no info, the log's version");
  const t0 = Date.now(), inf = await inspectDevice(new FakeDock({ info: { version: "2dcbfbf+", build: "2dcbfbf+" } }).access, { log: false });
  const i = inf.dock && inf.dock.info;
  ok(i && inf.dock.version === "2dcbfbf+" && i.model === "SMK-37 Pro" && i.board === "smk37" && i.flashId === "EB6014" &&
    i.flashSize === 1 << 20 && i.cores === 2 && i.soc === "AC791N" && i.mhz === 360 && i.largest === 400000 &&
    i.bleAddr === "C6:55:44:33:22:11" && i.modRam === 0x44000,
    `inspectDevice: INFO's record, its version without the log (${i && `${i.model}, flash ${i.flashId}, ${i.cores}CPU, BLE ${i.bleAddr}`}; ${Date.now() - t0} ms)`);
}
{
  const ota = await inspectDevice(new FakeFM1(image, "ota-FM-1_900", "FM-1_921").access);
  ok(ota.ota && ota.board === "fm1" && !ota.dock && ota.identity === "ota-FM-1_900", "inspectDevice: an FM-1 in update mode, nothing more asked");
  const none = await inspectDevice({ inputs: new Map(), outputs: new Map() });
  ok(!none.identity && !none.dock, "inspectDevice: no device");
}

// ?demo's simulated device (docs/demo.js) behaves as the real one for the page's flows
{
  const { Device, SCENES } = await import("../docs/demo.js");
  const docks = {};
  if (dir && existsSync(`${dir}/index.json`)) {
    const index = JSON.parse(readFileSync(`${dir}/index.json`, "utf8"));
    for (const [id, entry] of Object.entries(index.modules || {})) {
      const blob = new Uint8Array(readFileSync(`${dir}/${entry.file}`));
      docks[id] = { blob, info: moduleInfo(blob) };
    }
  }
  const dev = new Device(SCENES.fm1, image.length, "0.6", "FM-1_922");
  const seen = await inspectDevice(dev.access);
  ok(seen.identity === "FM-1_921" && seen.board === "fm1" && seen.dock && seen.dock.version === "0.5" &&
    seen.dock.modules.some((m) => m.name === "FM-1 SID" && m.kind === "deployed"),
    `demo: an FM-1 with fm1-dock 0.5 and FM-1 SID (free ${seen.dock && seen.dock.hello.free} B, of 296 KiB)`);
  if (docks.amb && docks.fomni) {
    const e = await reject(addModule(dev.access, docks.amb, yes, () => {}));
    ok(e && e.code === "space", "demo: AMB-1 beside FM-1 SID does not fit (space)");
    ok(await removeModule(dev.access, "FM-1 SID", yes) === "done", "demo: FM-1 SID removed");
    ok(await addModule(dev.access, docks.amb, yes, () => {}) === "AMB-1" && await addModule(dev.access, docks.fomni, yes, () => {}) === "FOMNI",
      "demo: then AMB-1 and FoMni both go in");
    const after = await inspectDevice(dev.access, { log: false });
    ok(after.dock.modules.filter((m) => m.kind === "deployed").map((m) => m.name).join() === "AMB-1,FOMNI",
      `demo: its list says so (free ${after.dock.hello.free} B, largest ${after.dock.hello.largest} B)`);
  }
  // a synth with its data pack (modules.json "packs"): VECTOR37 and V37-WT, the catalog's own files
  const V37 = new URL("../docs/modules/vector37.dock", import.meta.url), WT = new URL("../docs/modules/v37-wt.dock", import.meta.url);
  if (existsSync(V37) && existsSync(WT)) {
    const load = (u) => { const blob = new Uint8Array(readFileSync(u)); return { blob, info: moduleInfo(blob) }; };
    const v37 = load(V37), wt = load(WT);
    const names = (d) => d.deployed.map((m) => `${m.name}:${m.kind}`).join();
    // the two (300 KiB) are more than the demo's 296 KiB: refused before anything is sent, nothing asked
    const d1 = new Device(SCENES.fresh, image.length, "0.6", "FM-1_922"), asked1 = [];
    const e1 = await reject(addModule(d1.access, v37, async (q) => { asked1.push(q); return true; }, () => {}, [wt]));
    ok(e1 && e1.code === "space" && !asked1.length && !d1.deployed.length && /V37-WT/.test(e1.message),
      `packs: a synth and its pack that do not fit together: refused up front ("${e1 && e1.message}")`);
    // smaller stand-ins (their headers, 40 and 20 KB: the demo is slow to send): both go in, the bigger first, after one question
    const stand = (x, n) => { const blob = Uint8Array.from({ length: n }, (_, i) => (i < 80 ? x.blob[i] : i & 255)); return { blob, info: moduleInfo(blob) }; };
    const syn = stand(v37, 40960), pk = stand(wt, 20480);
    const d2 = new Device(SCENES.fresh, image.length, "0.6", "FM-1_922"), asked2 = [], steps = [];
    const got = await addModule(d2.access, syn, async (q) => { asked2.push(q); return true; }, (x, t) => steps.push([x, t]), [pk]);
    const s2 = await inspectDevice(d2.access, { log: false });
    ok(got === "VECTOR37" && names(d2) === "VECTOR37:2,V37-WT:6" && asked2.length === 1 && /VECTOR37 and its data pack V37-WT/.test(asked2[0]),
      `packs: the synth, then its pack, one question ("${asked2[0]}")`);
    ok(s2.dock.modules.some((m) => m.name === "V37-WT" && m.kind === "pack") && s2.dock.modules[s2.dock.hello.cur].name === "VECTOR37",
      "packs: LIST says kind 6 (pack) for it, and the synth plays");
    ok(steps.every(([x], i) => i === 0 || x >= steps[i - 1][0]) && steps.at(-1)[0] <= 1 && steps.some(([, t]) => /V37-WT \(its data pack\)/.test(t)),
      "packs: the progress runs once over both");
    // the pack gone (as with the tools): Add sends only the pack, not the synth again
    ok(await removeModule(d2.access, "V37-WT", yes) === "done" && names(d2) === "VECTOR37:2", "packs: a pack removed on its own");
    const asked3 = [], logAt = d2.logBase + d2.logText.length;
    await addModule(d2.access, syn, async (q) => { asked3.push(q); return true; }, () => {}, [pk]);
    const since = d2.logText.slice(Math.max(0, logAt - d2.logBase));
    ok(names(d2) === "VECTOR37:2,V37-WT:6" && /^Add VECTOR37's data pack V37-WT/.test(asked3[0])
      && (since.match(/receiving/g) || []).length === 1, `packs: the synth there, only its pack goes ("${asked3[0]}")`);
    // with the pack there, an add sends only the synth
    const asked4 = [];
    await addModule(d2.access, syn, async (q) => { asked4.push(q); return true; }, () => {}, [pk]);
    ok(/^Update VECTOR37 in/.test(asked4[0]) && names(d2).split(",").sort().join() === "V37-WT:6,VECTOR37:2", `packs: the pack there is not sent again ("${asked4[0]}")`);
    // Remove: the synth and the packs named, one question
    const asked5 = [];
    ok(await removeModule(d2.access, "VECTOR37", async (q) => { asked5.push(q); return true; }, ["V37-WT"]) === "done" && !d2.deployed.length
      && /VECTOR37 and its data pack V37-WT/.test(asked5[0]), `packs: removed with the synth ("${asked5[0]}")`);
    // a pack the device refuses: the synth this add put in is deleted again
    const d3 = new Device(SCENES.fresh, image.length, "0.6", "FM-1_922"), orig = d3.dock.bind(d3);
    d3.dock = (r) => {
      if (r && r.cmd === CMD.COMMIT && d3.rxd && d3.rxd.name === "V37-WT") { d3.rxd = null; d3.reply(r.cmd, r.seq, [4], 10); return; }
      orig(r);
    };
    const e3 = await reject(addModule(d3.access, syn, yes, () => {}, [pk]));
    ok(e3 && e3.code === "half" && !d3.deployed.length, `packs: its pack refused, the synth taken out again ("${e3 && e3.message}")`);
  } else console.log("(no docs/modules/vector37.dock: the data pack checks are skipped)");
  const stock = new Device(SCENES.stock, image.length, "0.6", "FM-1_922");
  const s0 = await inspectDevice(stock.access, { log: false });
  ok(s0.identity === "FM-1_015" && !s0.dock, "demo: stock firmware, no fm1-dock");
  const got = await installOn(stock.access, pkg, "fm1-dock", yes, () => {});
  const s1 = await inspectDevice(stock.access);
  ok(got === "FM-1_922" && s1.dock && s1.dock.version === "0.6", "demo: fm1-dock installed over the stock firmware, and it answers");
}

// ------------------------------------------------------------------ Try it (docs/tryit.js, tools/tryit.py) ---
{
  const { emulatorUrl, tryOutNews, tryIndex } = await import("../docs/tryit.js");
  const page = "https://joakimeriksson.github.io/fm1-dock/#modules";
  const idx = { firmware: "fm1dock", modules: { monk: { flash: "monk.flash", script: "monk.txt" }, cs1: { script: "cs1.txt" } } };
  const u = emulatorUrl(page, idx, "monk");
  ok(u.origin === "https://joakimeriksson.github.io" && u.pathname === "/fm1-emu/" && u.searchParams.get("embed") === "1"
    && u.searchParams.get("fw") === "fm1dock" && u.searchParams.get("flash") === "/fm1-dock/tryit/monk.flash"
    && u.searchParams.get("script") === "/fm1-dock/tryit/monk.txt", `try it: the emulator beside the page, its files by path (${u})`);
  const b = emulatorUrl("http://localhost:8642/fm1-dock/", idx, "cs1", { embed: false });
  ok(b.href === "http://localhost:8642/fm1-emu/?fw=fm1dock&script=%2Ffm1-dock%2Ftryit%2Fcs1.txt", "try it: a built-in has a script only; the full page without embed");
  ok(emulatorUrl(page, idx, "gator") === null && emulatorUrl(page, null, "monk") === null, "try it: none for a module without files");
  const pk = emulatorUrl(page, { ...idx, package: { file: "../fw/fm1-dock-1.0.0.fwsc", name: "fm1-dock 1.0.0" } }, "monk");
  ok(pk.searchParams.get("package") === "https://joakimeriksson.github.io/fm1-dock/fw/fm1-dock-1.0.0.fwsc" && !pk.searchParams.has("fw")
    && pk.searchParams.get("name") === "fm1-dock 1.0.0" && pk.searchParams.get("flash") === "/fm1-dock/tryit/monk.flash",
    `try it: the package the flash is laid out for (the site's fw/ copy), booted by URL (${pk})`);
  const frameWin = {}, msg = (o) => ({ origin: "https://joakimeriksson.github.io", source: frameWin, data: { source: "fm1-emu", type: "tryout", ...o } });
  ok(tryOutNews(msg({ state: "playing" }), frameWin, "https://joakimeriksson.github.io").state === "playing", "try it: the emulator's news is read");
  ok(tryOutNews({ ...msg({ state: "playing" }), origin: "https://example.com" }, frameWin, "https://joakimeriksson.github.io") === null
    && tryOutNews({ ...msg({ state: "playing" }), source: {} }, frameWin, "https://joakimeriksson.github.io") === null
    && tryOutNews(msg({ state: "pwned" }), frameWin, "https://joakimeriksson.github.io") === null, "try it: news from elsewhere, another window or of another kind is not");
  ok(await tryIndex(async () => ({ ok: false })) === null && await tryIndex(async () => { throw new Error("offline"); }) === null,
    "try it: no tryit/index.json, no Try it");

  // the generated files (tools/tryit.py OUT): each script a SELECT (SAFE: the sine) of the module's name; each
  // add-on's flash the tables and the module with its data packs as deploys leave them on an empty unit: a table per
  // deploy (DT_A seq 1, DT_B seq 2, ...), the first in the plain area's start, the rest after it or in the image's room
  // (index.json's package: its start and chip key), encrypted there; each one's header, place and CRC as its entry says
  const tdir = process.argv[3];
  if (tdir && existsSync(`${tdir}/index.json`)) {
    const index = JSON.parse(readFileSync(`${tdir}/index.json`, "utf8"));
    const XIP = (off) => 0x02000000 + off - 0x4000, DP_LO = 0x96000, DP_HI = 0xE0000, DT_A = 0x93000, DT_B = 0x94000, ROOM_HI = 0x93000;
    const room = index.package && index.package.room ? [index.package.room, index.package.key] : null;
    const dv = (b) => new DataView(b.buffer, b.byteOffset, b.byteLength);
    const sfc = (b, base, key) => {             // the SFC cipher (its own inverse), base: b's offset in the app area
      const o = Uint8Array.from(b);
      for (let i = 0; i < o.length; i += 32)
        for (let k = (key ^ ((base + i) >> 2)) & 0xffff, j = i; j < Math.min(i + 32, o.length); j++) {
          o[j] ^= k & 0xff;
          k = ((k << 1) ^ (k & 0x8000 ? 0x1021 : 0)) & 0xffff;
        }
      return o;
    };
    const table = (t) => {                      // [seq, [[magic, xip, size, crc]]] of a valid copy, else null
      const tv = t && dv(t), n = t ? tv.getUint32(8, true) : 0;
      if (!t || tv.getUint32(0, true) !== 0x54444248 || n > 32 || tv.getUint32(12, true) !== crc32(t.subarray(4, 12 + 4 + 16 * n).filter((_, i) => i < 8 || i >= 12)))
        return null;
      return [tv.getUint32(4, true), Array.from({ length: n }, (_, i) => [0, 4, 8, 12].map((k) => tv.getUint32(16 + 16 * i + k, true)))];
    };
    for (const [id, e] of Object.entries(index.modules)) {
      const sc = readFileSync(`${tdir}/${e.script}`, "utf8").trim();
      const m = /^(\d+):m([0-9a-f]+)$/.exec(sc);
      const f = m && parse(Uint8Array.from(m[2].match(/../g), (h) => parseInt(h, 16)));
      const name = f && new TextDecoder().decode(f.d.subarray(0, 24)).replace(/\0.*$/s, "");
      ok(f && (f.cmd === CMD.SELECT ? name === e.module : f.cmd === CMD.SAFE && id === "sine"),
        `try it ${id}: ${f && f.cmd === CMD.SAFE ? "SAFE" : `SELECT ${name}`} at ${m && m[1]} ms`);
      if (!e.flash) continue;
      const raw = new Uint8Array(readFileSync(`${tdir}/${e.flash}`));
      const secs = new Map();
      for (let o = 0; o + 4100 <= raw.length; o += 4100) secs.set(dv(raw).getUint32(o, true), raw.subarray(o + 4, o + 4100));
      const a = table(secs.get(DT_A)), b = table(secs.get(DT_B));
      const last = a && (!b || a[0] > b[0]) ? a : b;             // (the copy in force: the higher sequence number)
      const prev = last && (last === a ? b : a), blank = (s) => s && s.every((x) => x === 0xff);
      const tablesOk = last && last[1].length === last[0] && (last[0] === 1 ? blank(secs.get(last === a ? DT_B : DT_A))
        : prev && prev[0] === last[0] - 1 && prev[1].every((s, i) => s.join() === last[1][i].join()));
      const names = [], places = [];
      let all = !!tablesOk;
      for (const [magic, x, size, crc] of tablesOk ? last[1] : []) {
        const at = x - 0x02000000 + 0x4000, inRoom = room && at >= room[0] && at < ROOM_HI;
        let mod = new Uint8Array(Math.ceil(size / 4096) * 4096);
        for (let o = 0; o < mod.length; o += 4096) { const s = secs.get(at + o); if (s) mod.set(s, o); else all = false; }
        if (!(at >= DP_LO && at + mod.length <= DP_HI) && !inRoom) all = false;
        if (inRoom) mod = Uint8Array.from([...sfc(mod.subarray(0, size), at - 0x4000, room[1]), ...mod.subarray(size)]);
        const head = all && moduleInfo(mod), mv = dv(mod);
        const n = all ? mv.getUint32(68, true) : 0, io = (80 + 4 * n + 255) & ~255;
        const isz = head ? head.code + head.data + head.rt : 0;
        all = all && magic === 0x544f4c53 && mv.getUint32(64, true) === x + io && io + isz === size
          && crc32(Uint8Array.from([...mod.subarray(0, 76), ...mod.subarray(80, 80 + 4 * n), ...mod.subarray(io, io + isz)])) === crc
          && mv.getUint32(76, true) === crc;
        names.push(head && head.name);
        places.push(`${at.toString(16)}${inRoom ? " (room)" : ""}`);
      }
      const packs = (e.packs || []).length;
      ok(tablesOk && all && names.includes(e.module) && last[1][0][1] === XIP(DP_LO) && names.length === 1 + packs,
        `try it ${id}: ${e.flash}, ${names.join(" + ")} at ${places.join(", ")}, the tables and CRCs`);
    }
  } else console.log("(no tryit dir: its files are not checked)");
}

console.log(failed ? `INSTALL TESTS FAILED (${failed})` : "install tests passed");
process.exit(failed ? 1 : 0);
