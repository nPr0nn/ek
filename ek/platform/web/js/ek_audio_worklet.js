// @ts-nocheck: AudioWorkletGlobalScope's names aren't in TypeScript's DOM lib.
// The audio thread's last step on the web (ek/platform/web/ek_audio_web.c):
// copies mixed stereo frames out of the ring in the engine's shared memory,
// 128 per call, and moves the read index on. The engine's audio worker keeps
// the ring filled; when it falls behind, this plays silence and waits.

class EkAudio extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const o = options.processorOptions;
    this.samples = new Float32Array(o.buffer, o.ring, o.frames * 2);
    this.words = new Uint32Array(o.buffer, 0, Math.floor(o.buffer.byteLength / 4));
    this.read = o.read >>> 2;
    this.write = o.write >>> 2;
    this.mask = o.frames - 1;
    this.underruns = 0;
  }

  process(inputs, outputs) {
    const out = outputs[0];
    const left = out[0];
    const right = out[1] ?? out[0];
    const n = left.length;
    const r = Atomics.load(this.words, this.read);
    const have = (Atomics.load(this.words, this.write) - r) >>> 0;
    if (have < n) {
      left.fill(0);
      right.fill(0);
      if ((this.underruns++ & 255) === 0 && this.underruns > 1) this.port.postMessage({ underruns: this.underruns });
      return true;
    }
    const s = this.samples;
    for (let i = 0; i < n; i++) {
      const j = ((r + i) & this.mask) * 2;
      left[i] = s[j];
      right[i] = s[j + 1];
    }
    Atomics.store(this.words, this.read, (r + n) >>> 0);
    return true;
  }
}

registerProcessor('ek-audio', EkAudio);
