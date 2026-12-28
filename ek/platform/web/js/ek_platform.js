// @ts-check
/// <reference lib="dom" />
/// <reference lib="dom.iterable" />
/// <reference lib="esnext" />
// The page side of the web platform (ek/platform/web/ek_platform_web.c).
// It owns the canvas, the DOM events and the frame loop, and answers the
// ek_js_* imports. index.html composes it with ek_gpu_webgpu.js and, in the
// threaded build, ek_threads.js.
//
// Memory may be shared (threaded build): views of it can't go to TextDecoder,
// and it grows from C at any time, so every access takes a fresh view.
//
// Plain JS with JSDoc types and @ts-check: editors and `deno check` type-check
// it, and the browser loads it with no build step.

/** ek_err_t values (ek_base.h). */
const ERR = { OK: 0, NOT_FOUND: 1, IO: 2, OUT_OF_MEMORY: 5, INVALID_ARGUMENT: 6 };
/** Modifier bits, the same as EK_MOD_* in ek_platform.h. */
const MOD = { SHIFT: 1, CTRL: 2, ALT: 4, SUPER: 8, CAPS_LOCK: 16, NUM_LOCK: 32 };
const LOG_LEVELS = ['debug', 'info', 'warn', 'error', 'fatal'];

/**
 * sp.h calls into WASI for OS work the engine never asks of it on the web;
 * every such call answers ENOSYS.
 */
export const wasiStub = new Proxy({}, { get: () => () => 52 });

/** @param {string} message */
function warn(message) {
  console.warn(`[warn] platform: ${message}`);
}

/** A new frame starts beside at most this many the GPU hasn't finished (none would leave it idle between frames). */
const FRAMES_AHEAD = 1;
/** Frames a game gets for its last saves once the GPU device is lost. */
const FAREWELL_FRAMES = 120;

/**
 * @param {HTMLCanvasElement} canvas
 * @param {{ onStop?: (error?: unknown) => void, unfinished?: () => number, lost?: () => string,
 *           onError?: (line: string) => void }} [options] unfinished: frames the GPU still works on; lost: why the
 *   device is gone, '' while it isn't; onError: gets every error line of the log
 */
export function createPlatform(canvas, options = {}) {
  /** @type {any} */
  let ex = null; // the wasm exports, once bound
  /** @type {WebAssembly.Memory | null} */
  let memory = null;
  let p = 0; // the C platform pointer, passed back on every call
  let scratch = 0; // the C buffer for strings sent to C
  let running = false;
  let lastScale = 0;
  let mouseX = 0;
  let mouseY = 0;

  /** @type {Map<string, Uint8Array>} preloaded data files */
  const files = new Map();
  const DROP_MOST = 256 * 1024 * 1024; // bytes (EK_WEB_DROP_MOST): larger files are not read, only their size is known
  /** @type {Map<string, { size: number, bytes?: Uint8Array }>} files dropped on the canvas, by name, until the next drop */
  const dropped = new Map();
  /** @type {Map<string, string> | null} the keyboard layout (KeyboardEvent.code -> what it types), where browsers say */
  let layout = null;
  /** @type {HTMLTextAreaElement | null} the hidden field text input goes through while it is on */
  let field = null;
  let fieldActive = false;
  /** @type {HTMLLinkElement | null} our favicon */
  let icon = null;
  // Frame intervals, for the display's refresh rate (browsers don't say).
  /** @type {number[]} */
  const intervals = [];
  let lastFrame = 0;
  let refreshKnown = false;
  /** @type {AudioContext | null} the audio device (ek_audio_web.c), threaded pages only */
  let audio = null;
  /** @type {MediaStreamAudioDestinationNode | null} tapped by MediaRecorder during web capture */
  let audioDest = null;
  /** @type {MediaRecorder | null} active browser video capture */
  let recorder = null;
  /** @type {MediaStream | null} */
  let captureStream = null;
  /** @type {Map<string, Promise<IDBDatabase>>} open save databases, by name */
  const saveDbs = new Map();
  let askedPersist = false;
  const decoder = new TextDecoder();
  const encoder = new TextEncoder();

  // Growing memory detaches old views, so take a fresh one every time.
  const bytes = () => new Uint8Array(/** @type {WebAssembly.Memory} */ (memory).buffer);
  /** @param {number} ptr @param {number} len */
  const str = (ptr, len) => decoder.decode(bytes().slice(ptr, ptr + len)); // slice: a private copy

  const imports = {
    /** @param {number} level @param {number} ptr @param {number} len */
    ek_js_log(level, ptr, len) {
      const text = str(ptr, len).replace(/\n$/, '');
      const name = LOG_LEVELS[level] ?? 'info';
      if (name === 'error' || name === 'fatal') {
        console.error(text);
        options.onError?.(text);
      } else if (name === 'warn') console.warn(text);
      else if (name === 'debug') console.debug(text);
      else console.log(text);
    },
    ek_js_time_ms: () => performance.now(),
    ek_js_core_count: () => navigator.hardwareConcurrency || 1,
    /** Fills f64[2]: milliseconds since 1970 (UTC), minutes east of UTC. @param {number} out */
    ek_js_date(out) {
      const d = new Date();
      new Float64Array(/** @type {WebAssembly.Memory} */ (memory).buffer, out, 2).set([d.getTime(), -d.getTimezoneOffset()]);
    },

    /** @param {number} ptr @param {number} len */
    ek_js_data_size(ptr, len) {
      const file = files.get(str(ptr, len));
      return file ? file.length : -1;
    },
    /** @param {number} ptr @param {number} len @param {number} dst */
    ek_js_data_copy(ptr, len, dst) {
      const file = files.get(str(ptr, len));
      if (file) bytes().set(file, dst);
    },

    /** @param {number} ptr @param {number} len @param {number} out @param {number} cap */
    ek_js_env(ptr, len, out, cap) {
      const value = new URLSearchParams(location.search).get(str(ptr, len));
      if (value === null) return -1;
      const encoded = encoder.encode(value);
      if (out && cap >= encoded.length) bytes().set(encoded, out);
      return encoded.length;
    },

    /** @param {number} ptr @param {number} len */
    ek_js_window_title(ptr, len) {
      document.title = str(ptr, len);
    },
    /** @param {number} on */
    ek_js_window_fullscreen(on) {
      if (on) {
        canvas.requestFullscreen().catch((e) => warn(`fullscreen refused (${e.message}); ask from a key or click`));
      } else if (document.fullscreenElement) {
        document.exitFullscreen();
      }
    },
    /** @param {number} ptr @param {number} len */
    ek_js_cursor(ptr, len) {
      canvas.style.cursor = str(ptr, len);
    },
    /** @param {number} on */
    ek_js_pointer_lock(on) {
      if (!on) {
        if (document.pointerLockElement === canvas) document.exitPointerLock();
        return;
      }
      // Unaccelerated motion where the browser offers it, like raw input on desktop.
      /** @param {any} result */
      const refused = (result) => {
        if (result && typeof result.catch === 'function') {
          result.catch(/** @param {Error} e */ (e) => warn(`pointer lock refused (${e.message}); ask from a key or click`));
        }
      };
      const raw = /** @type {any} */ (canvas.requestPointerLock)({ unadjustedMovement: true });
      if (raw && typeof raw.catch === 'function') {
        raw.catch(() => refused(/** @type {any} */ (canvas.requestPointerLock())));
      }
    },
    /** @param {number} ptr @param {number} len */
    ek_js_clipboard_write(ptr, len) {
      const text = str(ptr, len);
      if (!navigator.clipboard) return warn('no clipboard access (the page needs https or localhost)');
      navigator.clipboard.writeText(text).catch((e) => warn(`clipboard write refused (${e.message})`));
    },

    /**
     * The browser's gamepads into C's ek_web_pad_raw_t array (offsets there).
     * @param {number} ptr @param {number} count
     */
    ek_js_pads_read(ptr, count) {
      const pads = navigator.getGamepads ? navigator.getGamepads() : [];
      const view = new DataView(/** @type {WebAssembly.Memory} */ (memory).buffer);
      for (let i = 0; i < count; i++) {
        const at = ptr + i * 176;
        const pad = pads[i];
        if (!pad || !pad.connected) {
          view.setUint32(at, 0, true);
          continue;
        }
        let pressed = 0;
        const buttons = Math.min(pad.buttons.length, 20);
        for (let b = 0; b < buttons; b++) {
          if (pad.buttons[b].pressed) pressed |= 1 << b;
          view.setFloat32(at + 12 + b * 4, pad.buttons[b].value, true);
        }
        for (let a = 0; a < 4; a++) view.setFloat32(at + 92 + a * 4, pad.axes[a] ?? 0, true);
        const id = encoder.encode(pad.id).subarray(0, 64);
        view.setUint32(at, 1, true);
        view.setUint32(at + 4, (pad.mapping === 'standard' ? 1 : 0) | (/** @type {any} */ (pad).vibrationActuator ? 2 : 0), true);
        view.setUint32(at + 8, pressed >>> 0, true);
        view.setUint32(at + 108, id.length, true);
        bytes().set(id, at + 112);
      }
    },
    /** @param {number} index @param {number} low @param {number} high */
    ek_js_pad_rumble(index, low, high) {
      const pad = navigator.getGamepads ? navigator.getGamepads()[index] : null;
      const actuator = pad && /** @type {any} */ (pad).vibrationActuator;
      if (!actuator) return;
      // The longest effect browsers allow; the engine stops it when its time is up.
      if (low > 0 || high > 0) {
        actuator.playEffect('dual-rumble', { duration: 5000, strongMagnitude: low, weakMagnitude: high }).catch(() => {});
      } else if (actuator.reset) {
        actuator.reset().catch(() => {});
      }
    },

    /** @param {number} ptr @param {number} width @param {number} height */
    ek_js_set_icon(ptr, width, height) {
      if (!ptr) {
        icon?.remove();
        icon = null;
        return;
      }
      const c = document.createElement('canvas');
      c.width = width;
      c.height = height;
      const ctx = /** @type {CanvasRenderingContext2D} */ (c.getContext('2d'));
      const image = ctx.createImageData(width, height);
      image.data.set(bytes().subarray(ptr, ptr + width * height * 4));
      ctx.putImageData(image, 0, 0);
      if (!icon) {
        icon = document.createElement('link');
        icon.rel = 'icon';
        document.head.appendChild(icon);
      }
      icon.href = c.toDataURL('image/png');
    },
    /** @param {number} opacity */
    ek_js_set_opacity(opacity) {
      canvas.style.opacity = String(opacity);
    },
    ek_js_focus() {
      window.focus();
    },
    /** @param {number} out f32[8] */
    ek_js_screen(out) {
      const view = new Float32Array(/** @type {WebAssembly.Memory} */ (memory).buffer, out, 8);
      const s = /** @type {any} */ (screen);
      const dpr = devicePixelRatio;
      const sorted = [...intervals].sort((a, b) => a - b);
      const median = sorted.length ? sorted[sorted.length >> 1] : 0;
      view.set([screen.width * dpr, screen.height * dpr, (s.availLeft ?? 0) * dpr, (s.availTop ?? 0) * dpr,
        screen.availWidth * dpr, screen.availHeight * dpr, dpr, median > 0 ? Math.round(10000 / median) / 10 : 0]);
    },
    /** @param {number} ptr @param {number} len @param {number} out @param {number} cap */
    ek_js_key_label(ptr, len, out, cap) {
      const label = layout?.get(str(ptr, len));
      if (!label) return -1;
      const encoded = encoder.encode(label);
      if (encoded.length > cap) return -1;
      bytes().set(encoded, out);
      return encoded.length;
    },
    /**
     * On: a hidden text field over the rect (window pixels) takes the focus,
     * so IMEs compose into it and phones show their keyboard. Off: it goes.
     * @param {number} on @param {number} x @param {number} y @param {number} w @param {number} h
     */
    ek_js_text_input(on, x, y, w, h) {
      if (!on) {
        fieldActive = false;
        field?.blur();
        return;
      }
      if (!field) field = makeField();
      const rect = canvas.getBoundingClientRect();
      const scale = pixelScale();
      Object.assign(field.style, {
        left: `${rect.left + x / scale}px`, top: `${rect.top + y / scale}px`,
        width: `${Math.max(w / scale, 1)}px`, height: `${Math.max(h / scale, 1)}px`,
      });
      fieldActive = true;
      field.focus({ preventScroll: true });
    },
    /** @param {number} ptr @param {number} len */
    ek_js_open_url(ptr, len) {
      // Popup blockers let this through within a few seconds of a click or key.
      const opened = window.open(str(ptr, len), '_blank');
      if (!opened) {
        warn('open_url: the browser blocked the new tab (call it right after a click or key)');
        return 0;
      }
      opened.opener = null;
      return 1;
    },
    /** @param {number} ptr @param {number} len @param {number} data @param {number} size */
    ek_js_offer_file(ptr, len, data, size) {
      // A copy: the program's memory may be shared, and grows.
      const copy = bytes().slice(data, data + size);
      const link = document.createElement('a');
      link.href = URL.createObjectURL(new Blob([copy]));
      link.download = str(ptr, len);
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 60000);
    },
    /** @param {number} ptr @param {number} len */
    ek_js_drop_size(ptr, len) {
      return dropped.get(str(ptr, len))?.size ?? -1;
    },
    /** @param {number} ptr @param {number} len @param {number} dst */
    ek_js_drop_copy(ptr, len, dst) {
      const file = dropped.get(str(ptr, len))?.bytes;
      if (file) bytes().set(file, dst);
      return file ? 1 : 0;
    },

    /**
     * A save request (ek_io_op_t: 1 read, 2 write, 3 delete, 4 list) on IndexedDB. Finishes
     * through ek_web_io_alloc / ek_web_io_done, between frames.
     * @param {number} slot @param {number} op @param {number} dbPtr @param {number} dbLen
     * @param {number} namePtr @param {number} nameLen @param {number} dataPtr @param {number} dataLen
     */
    ek_js_io(slot, op, dbPtr, dbLen, namePtr, nameLen, dataPtr, dataLen) {
      const db = str(dbPtr, dbLen) || new URLSearchParams(location.search).get('sample') || 'game';
      const name = str(namePtr, nameLen);
      const data = op === 2 ? bytes().slice(dataPtr, dataPtr + dataLen) : null; // a copy, now
      if (op === 2) writes++;
      saveRequest(db, op, name, data).finally(() => { if (op === 2) writes--; }).then(
        (result) => ioDone(slot, ERR.OK, result),
        (/** @type {any} */ e) => {
          const code = typeof e === 'number' ? e : e?.name === 'QuotaExceededError' ? ERR.OUT_OF_MEMORY : ERR.IO;
          if (typeof e !== 'number') warn(`save request failed (${e?.message ?? e})`);
          ioDone(slot, code, null);
        });
    },

    // Audio: an AudioContext at the engine's rate and a worklet that reads
    // the ring the engine's audio worker fills in shared memory. Browsers
    // start the context only after a click or key: until then it waits.
    /** @param {number} ring @param {number} frames @param {number} read @param {number} write @param {number} rate */
    ek_js_audio_open(ring, frames, read, write, rate) {
      const shared = /** @type {WebAssembly.Memory} */ (memory).buffer;
      if (typeof AudioContext === 'undefined' || typeof SharedArrayBuffer === 'undefined' ||
          !(shared instanceof SharedArrayBuffer)) {
        return 0;
      }
      try {
        audio = new AudioContext({ sampleRate: rate, latencyHint: 'interactive' });
      } catch (e) {
        warn(`no AudioContext (${/** @type {Error} */ (e).message})`);
        return 0;
      }
      const ctx = audio;
      ctx.audioWorklet.addModule(new URL('./ek_audio_worklet.js', import.meta.url)).then(() => {
        const node = new AudioWorkletNode(ctx, 'ek-audio', {
          numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
          processorOptions: { buffer: shared, ring, frames, read, write },
        });
        node.port.onmessage = (e) => warn(`audio: the worklet ran dry (${e.data.underruns} times)`);
        node.connect(ctx.destination);
        if (typeof ctx.createMediaStreamDestination === 'function') {
          audioDest = ctx.createMediaStreamDestination();
          node.connect(audioDest);
        }
      }).catch((e) => warn(`audio worklet failed to load (${e.message})`));
      const events = ['pointerdown', 'keydown', 'touchend'];
      const resume = () => {
        if (ctx.state === 'running') return;
        ctx.resume().then(() => events.forEach((name) => window.removeEventListener(name, resume, true)), () => {});
      };
      events.forEach((name) => window.addEventListener(name, resume, true));
      resume(); // allowed already where the page had a gesture (a reload after a click)
      return ctx.sampleRate;
    },
    ek_js_audio_close() {
      audioDest = null;
      if (audio) audio.close();
      audio = null;
    },

    /**
     * Web video capture: canvas.captureStream + AudioWorklet track -> MediaRecorder.
     * Downloads the recorded file when stopped.
     * @param {number} namePtr @param {number} nameLen @param {number} withAudio @param {number} quality
     */
    ek_js_capture_start(namePtr, nameLen, withAudio, quality) {
      if (typeof canvas.captureStream !== 'function' || typeof MediaRecorder === 'undefined') {
        warn('capture: MediaRecorder or canvas.captureStream is not available in this browser');
        return 0;
      }
      if (recorder && recorder.state !== 'inactive') recorder.stop();
      const rawName = str(namePtr, nameLen) || 'capture.mp4';
      const baseName = rawName.split('/').pop() || 'capture.mp4';
      const wantMp4 = baseName.toLowerCase().endsWith('.mp4') || baseName.toLowerCase().endsWith('.mov');
      const candidates = wantMp4
        ? ['video/mp4;codecs=avc1.42E01E,mp4a.40.2', 'video/mp4', 'video/webm;codecs=vp9,opus', 'video/webm;codecs=vp8,opus', 'video/webm']
        : ['video/webm;codecs=vp9,opus', 'video/webm;codecs=vp8,opus', 'video/webm', 'video/mp4'];
      const mimeType = candidates.find((m) => MediaRecorder.isTypeSupported(m)) || '';
      const q = quality > 0 ? Math.min(Math.max(quality, 1), 100) : 70;
      const videoBitsPerSecond = Math.round((2 + (q / 100) * 14) * 1000000);
      try {
        const stream = canvas.captureStream(60);
        if (withAudio && audioDest) {
          for (const track of audioDest.stream.getAudioTracks()) stream.addTrack(track);
        }
        /** @type {Blob[]} */
        const chunks = [];
        const rec = new MediaRecorder(stream, mimeType ? { mimeType, videoBitsPerSecond } : { videoBitsPerSecond });
        rec.ondataavailable = (ev) => { if (ev.data && ev.data.size > 0) chunks.push(ev.data); };
        rec.onstop = () => {
          for (const t of stream.getVideoTracks()) t.stop();
          const type = rec.mimeType || mimeType || 'video/webm';
          const blob = new Blob(chunks, { type });
          const isWebm = type.includes('webm');
          const outName = isWebm && !baseName.toLowerCase().endsWith('.webm')
            ? baseName.replace(/\.[^.]+$/, '') + '.webm' : baseName;
          const url = URL.createObjectURL(blob);
          const a = document.createElement('a');
          a.href = url;
          a.download = outName;
          a.style.display = 'none';
          document.body.appendChild(a);
          a.click();
          a.remove();
          setTimeout(() => URL.revokeObjectURL(url), 10000);
        };
        rec.start(250);
        recorder = rec;
        captureStream = stream;
        return 1;
      } catch (e) {
        warn(`capture: MediaRecorder failed (${/** @type {Error} */ (e).message})`);
        return 0;
      }
    },
    ek_js_capture_stop() {
      if (recorder && recorder.state !== 'inactive') recorder.stop();
      recorder = null;
      captureStream = null;
    },

    // libm, which wasm doesn't have: clang turns these calls into imports.
    sinf: Math.sin, cosf: Math.cos, tanf: Math.tan, asinf: Math.asin, acosf: Math.acos, atanf: Math.atan,
    atan2f: Math.atan2, expf: Math.exp, logf: Math.log, powf: Math.pow, fmodf: (/** @type {number} */ a, /** @type {number} */ b) => a % b,
    sin: Math.sin, cos: Math.cos, tan: Math.tan, atan2: Math.atan2, exp: Math.exp, log: Math.log, pow: Math.pow,
    fmod: (/** @type {number} */ a, /** @type {number} */ b) => a % b,
  };

  /**
   * The hidden field text input goes through while on: off-screen to the eye
   * (transparent, no caret) but where the IME should put its window.
   */
  function makeField() {
    const f = document.createElement('textarea');
    f.setAttribute('autocomplete', 'off');
    f.setAttribute('autocapitalize', 'off');
    f.setAttribute('spellcheck', 'false');
    Object.assign(f.style, {
      position: 'fixed', opacity: '0', // fixed: never scrolls the page color: 'transparent', background: 'transparent', border: '0', padding: '0',
      resize: 'none', overflow: 'hidden', caretColor: 'transparent', fontSize: '16px', zIndex: '-1',
    });
    /** @param {string} text */
    const send = (text) => {
      for (const ch of text) ex.ek_web_text(p, /** @type {number} */ (ch.codePointAt(0)));
    };
    f.addEventListener('input', (e) => {
      const ie = /** @type {InputEvent} */ (e);
      if (ie.isComposing) return; // the composition ends with compositionend
      if (ie.data) send(ie.data);
      f.value = '';
    });
    f.addEventListener('compositionend', (e) => {
      send(/** @type {CompositionEvent} */ (e).data || '');
      f.value = '';
    });
    f.addEventListener('blur', () => {
      if (fieldActive) setTimeout(() => fieldActive && f.focus({ preventScroll: true }), 0); // keep it while on
    });
    document.body.appendChild(f);
    return f;
  }

  /** The keyboard layout, where the browser says (Chromium); asked again on focus. */
  function readLayout() {
    const kb = /** @type {any} */ (navigator).keyboard;
    if (!kb?.getLayoutMap) return;
    kb.getLayoutMap().then((/** @type {Map<string, string>} */ map) => { layout = map; }).catch(() => {});
  }

  /** @param {DragEvent} e */
  function onDrop(e) {
    e.preventDefault();
    const list = e.dataTransfer?.files;
    if (!list || !list.length) return;
    const scale = pixelScale();
    const x = e.offsetX * scale;
    const y = e.offsetY * scale;
    dropped.clear();
    for (const file of Array.from(list)) {
      const read = file.size > DROP_MOST ? Promise.resolve(null) : file.arrayBuffer().catch((err) => {
        warn(`could not read the dropped ${file.name} (${err})`);
        return null;
      });
      read.then((buffer) => {
        if (!running) return;
        dropped.set(file.name, buffer ? { size: buffer.byteLength, bytes: new Uint8Array(buffer) } : { size: file.size });
        const name = encoder.encode(file.name).subarray(0, 1024);
        bytes().set(name, scratch);
        ex.ek_web_drop(p, name.length, x, y);
      });
    }
  }

  /** @param {string} name */
  function openSaves(name) {
    let db = saveDbs.get(name);
    if (!db) {
      db = new Promise((resolve, reject) => {
        const req = indexedDB.open(`ek-saves:${name}`, 1);
        req.onupgradeneeded = () => req.result.createObjectStore('saves');
        req.onsuccess = () => resolve(req.result);
        req.onerror = () => reject(req.error);
      });
      saveDbs.set(name, db);
    }
    return db;
  }

  /**
   * One request in one transaction: IndexedDB runs transactions on a store in
   * the order they were made, so requests keep the game's order, and a
   * transaction is all or nothing, so writes are atomic.
   * @param {string} dbName @param {number} op @param {string} name @param {Uint8Array | null} data
   * @returns {Promise<Uint8Array | null>}
   */
  async function saveRequest(dbName, op, name, data) {
    const db = await openSaves(dbName);
    if (op === 2 && !askedPersist) {
      askedPersist = true;
      navigator.storage?.persist?.().catch(() => {}); // ask the browser not to evict saves under storage pressure
    }
    const tx = db.transaction('saves', op === 1 || op === 4 ? 'readonly' : 'readwrite');
    const store = tx.objectStore('saves');
    /** @param {IDBRequest} r @returns {Promise<any>} */
    const ask = (r) => new Promise((resolve, reject) => { r.onsuccess = () => resolve(r.result); r.onerror = () => reject(r.error); });
    const done = new Promise((resolve, reject) => { tx.oncomplete = resolve; tx.onerror = () => reject(tx.error); tx.onabort = () => reject(tx.error); });
    /** @type {Uint8Array | null} */
    let result = null;
    if (op === 1) {
      const value = await ask(store.get(name));
      if (!value) throw ERR.NOT_FOUND;
      result = value.data;
    } else if (op === 2) {
      store.put({ data, modified: Date.now() }, name);
    } else if (op === 3) {
      if ((await ask(store.count(name))) === 0) throw ERR.NOT_FOUND;
      store.delete(name);
    } else if (op === 4) {
      const [keys, values] = await Promise.all([ask(store.getAllKeys()), ask(store.getAll())]);
      const rows = keys.map((/** @type {string} */ k, /** @type {number} */ i) => ({ k, v: values[i] }))
        .sort((a, b) => Math.floor(a.v.modified / 1000) - Math.floor(b.v.modified / 1000) || (a.k < b.k ? -1 : a.k > b.k ? 1 : 0));
      result = encoder.encode(rows.map((r) => `${r.k}\t${r.v.data.length}\t${Math.floor(r.v.modified / 1000)}\n`).join(''));
    } else {
      throw ERR.INVALID_ARGUMENT;
    }
    await done; // the write is on disk (as far as the browser promises)
    return result;
  }

  /** @param {number} slot @param {number} err @param {Uint8Array | null} result */
  function ioDone(slot, err, result) {
    if (!running) return;
    let ptr = 0;
    if (result) {
      ptr = ex.ek_web_io_alloc(p, slot, result.length);
      bytes().set(result, ptr);
    }
    ex.ek_web_io_done(p, slot, err, ptr, result ? result.length : 0);
  }

  /** Canvas pixels per CSS pixel. */
  function pixelScale() {
    const rect = canvas.getBoundingClientRect();
    return rect.width ? canvas.width / rect.width : devicePixelRatio;
  }

  /** @param {KeyboardEvent | MouseEvent} e */
  function mods(e) {
    return (e.shiftKey ? MOD.SHIFT : 0) | (e.ctrlKey ? MOD.CTRL : 0) | (e.altKey ? MOD.ALT : 0) |
      (e.metaKey ? MOD.SUPER : 0) | (e.getModifierState('CapsLock') ? MOD.CAPS_LOCK : 0) |
      (e.getModifierState('NumLock') ? MOD.NUM_LOCK : 0);
  }

  /** Browser shortcuts the page leaves alone: reload, devtools, fullscreen, Ctrl/Cmd combos. */
  /** @param {KeyboardEvent} e */
  function browserKeeps(e) {
    return e.ctrlKey || e.metaKey || e.code === 'F5' || e.code === 'F11' || e.code === 'F12';
  }

  /** @param {KeyboardEvent} e @param {boolean} down */
  function onKey(e, down) {
    if (!running) return;
    // While the hidden field is on it gets the keys' default actions (typing,
    // composing) and its own events carry the text.
    const inField = fieldActive && document.activeElement === field;
    // Tab is ours even there: it would move the browser's focus off the canvas.
    if (!browserKeeps(e) && (!inField || e.code === 'Tab')) e.preventDefault();
    const code = encoder.encode(e.code).subarray(0, 256);
    bytes().set(code, scratch);
    ex.ek_web_key(p, code.length, down ? 1 : 0, e.repeat ? 1 : 0, mods(e));
    // Text from keydown's key otherwise: layouts and dead keys, no IME.
    const chars = Array.from(e.key);
    if (down && !inField && chars.length === 1 && !e.ctrlKey && !e.metaKey) {
      ex.ek_web_text(p, /** @type {number} */ (chars[0].codePointAt(0)));
    }
  }

  /** @param {MouseEvent} e */
  function mousePosition(e) {
    if (document.pointerLockElement !== canvas) {
      const scale = pixelScale();
      mouseX = e.offsetX * scale;
      mouseY = e.offsetY * scale;
    }
    return [mouseX, mouseY];
  }

  /** @param {boolean} on */
  function listen(on) {
    const method = on ? 'addEventListener' : 'removeEventListener';
    const opts = { passive: false };
    /** @type {[EventTarget, string, (e: any) => void][]} */
    const listeners = [
      [window, 'keydown', (e) => onKey(e, true)],
      [window, 'keyup', (e) => onKey(e, false)],
      [window, 'focus', () => { readLayout(); ex.ek_web_focus(p, 1); }],
      [canvas, 'dragover', (e) => { e.preventDefault(); if (e.dataTransfer) e.dataTransfer.dropEffect = 'copy'; }],
      [canvas, 'drop', onDrop],
      [window, 'blur', () => ex.ek_web_focus(p, 0)],
      [document, 'visibilitychange', visibility],
      [document, 'fullscreenchange', visibility],
      [canvas, 'mousemove', (e) => {
        const locked = document.pointerLockElement === canvas;
        const scale = locked ? 1 : pixelScale();
        const [x, y] = mousePosition(e);
        ex.ek_web_mouse_move(p, x, y, e.movementX * scale, e.movementY * scale);
      }],
      [canvas, 'mousedown', (e) => {
        const [x, y] = mousePosition(e);
        ex.ek_web_mouse_button(p, x, y, e.button, 1, mods(e));
      }],
      // On window, so a release outside the canvas still arrives.
      [window, 'mouseup', (e) => {
        const [x, y] = mousePosition(e);
        ex.ek_web_mouse_button(p, x, y, e.button, 0, mods(e));
      }],
      [canvas, 'wheel', (e) => {
        e.preventDefault();
        // One notch is about 100 pixels or 3 lines; +y away from the user.
        const unit = e.deltaMode === 0 ? 100 : e.deltaMode === 1 ? 3 : 1;
        ex.ek_web_mouse_wheel(p, e.deltaX / unit, (0 - e.deltaY) / unit); // 0 - x: no -0
      }],
      [canvas, 'mouseenter', (e) => { const [x, y] = mousePosition(e); ex.ek_web_mouse_inside(p, 1, x, y); }],
      [canvas, 'mouseleave', (e) => { const [x, y] = mousePosition(e); ex.ek_web_mouse_inside(p, 0, x, y); }],
      [canvas, 'contextmenu', (e) => e.preventDefault()],
    ];
    for (const [target, type, fn] of listeners) /** @type {any} */ (target)[method](type, fn, opts);
  }

  function visibility() {
    ex.ek_web_visibility(p, document.hidden ? 1 : 0, document.fullscreenElement ? 1 : 0);
  }

  // The canvas backing store follows its CSS size in device pixels.
  const resizer = new ResizeObserver((entries) => {
    const entry = entries[entries.length - 1];
    const box = entry.devicePixelContentBoxSize?.[0];
    const width = box ? box.inlineSize : Math.round(entry.contentRect.width * devicePixelRatio);
    const height = box ? box.blockSize : Math.round(entry.contentRect.height * devicePixelRatio);
    canvas.width = Math.max(1, width);
    canvas.height = Math.max(1, height);
    if (running) ex.ek_web_resize(p, canvas.width, canvas.height);
  });

  let writes = 0; // saves on their way to the disk
  let farewells = 0; // frames since the GPU device was lost
  // ?EK_PRESENT_WAIT=0: frames queue as deep as the browser likes, to compare (tools/testing/input_delay.mjs).
  const framesAhead = new URLSearchParams(location.search).get('EK_PRESENT_WAIT') === '0' ? Infinity : FRAMES_AHEAD;

  /** @param {unknown} [error] */
  function stop(error) {
    running = false;
    listen(false);
    resizer.disconnect();
    options.onStop?.(error);
  }

  // The GPU device is lost: the game loses the focus, which is when games save, and stops once its saves are on disk.
  function farewell() {
    if (!farewells++) ex.ek_web_focus(p, 0);
    if (farewells > FAREWELL_FRAMES || (farewells > 3 && !writes)) {
      stop(Object.assign(new Error(options.lost?.()), { name: 'DeviceLost' }));
      return true;
    }
    return false;
  }

  /** @param {number} now the display's time for this frame: even, unlike the moment we are called */
  function frame(now) {
    if (!running) return;
    if (lastFrame) {
      intervals.push(now - lastFrame);
      if (intervals.length > 120) intervals.shift();
      // The refresh rate is known once frames have been timed: have the engine read the screen again.
      if (intervals.length === 60 && !refreshKnown) {
        refreshKnown = true;
        ex.ek_web_monitors_changed(p);
      }
    }
    lastFrame = now;
    const lost = options.lost?.();
    if (lost && farewell()) return;
    // Browsers let frames queue up before a busy GPU, and input is on screen only after all of them.
    if (!lost && (options.unfinished?.() ?? 0) > framesAhead) {
      requestAnimationFrame(frame);
      return;
    }
    if (devicePixelRatio !== lastScale) {
      lastScale = devicePixelRatio;
      ex.ek_web_scale(p, lastScale);
    }
    try {
      if (!ex.ek_web_frame(p, now)) return stop();
    } catch (error) {
      console.error('[fatal] platform: the wasm module trapped:', error);
      return stop(error);
    }
    requestAnimationFrame(frame);
  }

  return {
    imports,

    /**
     * Fetches the data manifest's files, so ek_platform_read_data can be
     * synchronous for now: the shared folders (fonts, shaders, tests) and the
     * running sample's own, not the other samples' (data/<sample>/).
     * @param {string} base
     * @param {string} sample
     */
    async preload(base, sample) {
      const [response, listed] = await Promise.all([fetch(`${base}data/manifest.txt`), fetch(`${base}samples.txt`)]);
      if (!response.ok) return;
      const others = new Set(listed.ok ? (await listed.text()).split('\n').map((s) => s.trim()).filter(Boolean) : []);
      others.delete(sample);
      const paths = (await response.text()).split('\n').map((s) => s.trim()).filter(Boolean)
        .filter((path) => !others.has(path.split('/')[1] ?? ''));
      await Promise.all(paths.map(async (path) => {
        const file = await fetch(base + path);
        if (file.ok) files.set(path, new Uint8Array(await file.arrayBuffer()));
        else warn(`could not preload ${path} (${file.status})`);
      }));
    },

    /**
     * @param {WebAssembly.Instance} instance
     * @param {WebAssembly.Memory} wasmMemory the module's memory (imported when threaded)
     */
    start(instance, wasmMemory) {
      ex = instance.exports;
      memory = wasmMemory;
      resizer.observe(canvas, { box: 'device-pixel-content-box' });
      const rect = canvas.getBoundingClientRect();
      canvas.width = Math.max(1, Math.round(rect.width * devicePixelRatio));
      canvas.height = Math.max(1, Math.round(rect.height * devicePixelRatio));
      lastScale = devicePixelRatio;

      p = ex.ek_web_init(canvas.width, canvas.height, lastScale);
      if (!p) return stop(new Error('ek_web_init failed (see the log above)'));
      scratch = ex.ek_web_scratch(p);
      running = true;
      listen(true);
      readLayout();
      // The screen changing: another monitor, or another scale.
      const s = /** @type {any} */ (screen);
      if (typeof s.addEventListener === 'function') s.addEventListener('change', () => running && ex.ek_web_monitors_changed(p));
      const watchScale = () => {
        matchMedia(`(resolution: ${devicePixelRatio}dppx)`).addEventListener('change', () => {
          if (running) ex.ek_web_monitors_changed(p);
          watchScale();
        }, { once: true });
      };
      watchScale();
      ex.ek_web_focus(p, document.hasFocus() ? 1 : 0);
      visibility();
      requestAnimationFrame(frame);
    },
  };
}
