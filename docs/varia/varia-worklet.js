// SPDX-License-Identifier: GPL-3.0-only
// VARIA's engine in an AudioWorklet: varia.wasm (modules/varia/wasm/build.sh: the C engine VARIA plays on the
// FM-1 / SMK-37, its public tables and run-time waveforms). The page sends the wasm bytes once ({type: "wasm"}),
// a patch as VAP3 (or VAP2) bytes ({type: "vap"}: its MFX plays too), and notes. It answers {type: "ready"}, {type: "loaded", words} and, while
// it sounds, {type: "level", peak, frames} a few times a second.
class Varia extends AudioWorkletProcessor {
  constructor() {
    super();
    this.x = null;
    this.pending = null;
    this.frames = 0;
    this.peak = 0;
    this.port.onmessage = (e) => this.msg(e.data);
  }

  load(bytes) {
    this.x.va_w_panic();
    new Uint8Array(this.x.memory.buffer).set(bytes, this.x.va_w_patch());
    this.port.postMessage({ type: "loaded", words: this.x.va_w_load() });
  }

  async msg(m) {
    if (m.type === "wasm") {
      const { instance } = await WebAssembly.instantiate(m.bytes, {});
      this.x = instance.exports;
      this.x.va_w_setup(16, 0);                 // (the device's control rate)
      this.port.postMessage({ type: "ready" });
      if (this.pending) { this.load(this.pending); this.pending = null; }
      return;
    }
    if (m.type === "vap") { if (this.x) this.load(m.bytes); else this.pending = m.bytes; return; }
    if (!this.x) return;
    if (m.type === "noteOn") this.x.va_w_note_on(m.note, m.velocity ?? 100);
    else if (m.type === "noteOff") this.x.va_w_note_off(m.note);
    else if (m.type === "midi") this.x.va_w_midi(m.data[0], m.data[1] ?? 0, m.data[2] ?? 0);
    else if (m.type === "panic") this.x.va_w_panic();
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    if (!this.x || !out.length) return true;
    const n = out[0].length;
    const live = this.x.va_w_render(n);
    const buf = this.x.memory.buffer;
    const l = new Float32Array(buf, this.x.va_w_out(0), n), r = new Float32Array(buf, this.x.va_w_out(1), n);
    out[0].set(l);
    if (out[1]) out[1].set(r);
    if (live) {
      for (let i = 0; i < n; i++) { const a = Math.abs(l[i]); if (a > this.peak) this.peak = a; }
      this.frames += n;
      if (this.frames >= 8192) { this.port.postMessage({ type: "level", peak: this.peak, frames: this.frames }); this.frames = 0; this.peak = 0; }
    }
    return true;
  }
}
registerProcessor("varia", Varia);
