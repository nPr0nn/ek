// @ts-check
/// <reference lib="dom" />
/// <reference lib="dom.iterable" />
/// <reference lib="esnext" />
// The page side of the WebGPU backend (ek/gpu/webgpu/ek_gpu_webgpu.c). It
// owns the GPUDevice and every GPU object, kept by the slot index of the C
// handle, and decodes the frame's command stream.

/** Command ops, the same as EK_WG_OP_* in ek_gpu_webgpu.c. */
const OP = {
  PASS_BEGIN: 1, PASS_END: 2, SET_PIPELINE: 3, DRAW: 4, BIND: 5, BIND_TEXTURES: 6, SCISSOR: 7, UPLOAD_TEXTURE: 8,
  UPLOAD_BUFFER: 9, SET_INDEX: 10, DRAW_INDEXED: 11, VIEWPORT: 12, READ: 13,
};
/** Pipeline state words, the same as EK_WG_STATE_* in ek_gpu_webgpu.c. */
const STATE = {
  BLEND: 0, DEPTH_FORMAT: 1, DEPTH_FORMAT_LEN: 2, DEPTH_COMPARE: 3, DEPTH_WRITE: 4, CULL: 5, TOPOLOGY: 6, SAMPLES: 7,
  DEPTH_BIAS: 8, DEPTH_BIAS_SLOPE: 9, COUNT: 10,
};
/** @type {(GPUCompareFunction | undefined)[]} by ek_gpu_compare_t (0: none) */
const COMPARE = [undefined, 'less', 'less-equal', 'greater', 'greater-equal', 'equal', 'not-equal', 'always', 'never'];
/** @type {GPUCullMode[]} by ek_gpu_cull_t */
const CULL = ['none', 'back', 'front'];
/** @type {GPUPrimitiveTopology[]} by ek_gpu_topology_t */
const TOPOLOGY = ['triangle-list', 'line-list'];
/** @type {GPUIndexFormat[]} by ek_gpu_index_t */
const INDEX = ['uint32', 'uint16'];
/** EK_GPU_GLOBAL_BUFFERS: group 0 bindings 3 and 4. */
const GLOBALS = 2;
/**
 * EK_GPU_TEXTURE_SLOTS: group 1 holds this many textures (bindings 0..7) then a
 * depth texture (8); group 2 their samplers (0..7) then a comparison sampler (8).
 * Textures and samplers in groups of their own, as Shokado places them.
 */
const SLOTS = 8;
const DEPTH_BINDING = SLOTS;
/** @type {GPUAddressMode[]} by ek_gpu_wrap_t */
const WRAP = ['clamp-to-edge', 'repeat', 'mirror-repeat'];
/**
 * Colour blending by ek_gpu_blend_t (premultiplied colour; the same factors as
 * the Vulkan backend). 0: none.
 * @type {(GPUBlendState | undefined)[]}
 */
const BLEND = [
  undefined,
  { // premultiplied alpha: over
    color: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' },
    alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' },
  },
  { // additive
    color: { srcFactor: 'one', dstFactor: 'one', operation: 'add' },
    alpha: { srcFactor: 'one', dstFactor: 'one', operation: 'add' },
  },
  { // multiply: src * dst, then over
    color: { srcFactor: 'dst', dstFactor: 'one-minus-src-alpha', operation: 'add' },
    alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' },
  },
];
/** @type {GPULoadOp[]} by ek_gpu_load_t */
const LOAD = ['clear', 'load', 'clear']; // DONT_CARE: WebGPU has none, clearing is the cheap choice on tilers
/** @type {GPUStoreOp[]} by ek_gpu_store_t */
const STORE = ['store', 'discard'];

/** @param {string} message */
function error(message) {
  console.error(`[error] webgpu: ${message}`);
}

/**
 * An adapter and device for one power preference, kept only if a frame
 * reaches the canvas. retry: whether the other preference is worth trying.
 * @param {GPUPowerPreference} powerPreference
 * @param {GPUCanvasContext} context
 * @returns {Promise<{ device?: GPUDevice, why: string, retry: boolean }>}
 */
async function openDevice(powerPreference, context) {
  const adapter = await navigator.gpu.requestAdapter({ powerPreference });
  if (!adapter) {
    return { why: 'no WebGPU adapter: the browser turned GPU access off (blocklist, or its GPU process crashed this '
      + 'session). See chrome://gpu or about:support.', retry: false };
  }
  const info = adapter.info ?? {};
  const name = [info.vendor, info.architecture, info.device, info.description].filter(Boolean).join(' ')
    || '(browser hides it)';
  console.info(`[info] gpu: WebGPU adapter ${name}, asked ${powerPreference}`);
  if (info.isFallbackAdapter || /swiftshader/i.test(name)) {
    // Chromium on Linux falls back to SwiftShader unless its Vulkan backend is
    // on, which it refuses under Wayland.
    console.warn('[warn] gpu: WebGPU is a software rasterizer here (every pixel drawn on the CPU), so frame rates '
      + 'mean nothing. Chromium on Linux: run with --ozone-platform=x11 --enable-features=Vulkan --use-angle=vulkan.');
  }
  /** @type {GPUDevice} */
  let device;
  try {
    device = await adapter.requestDevice();
  } catch (e) {
    // Firefox 158: once a page with a WebGPU device reloads or navigates in a
    // tab, every later requestDevice in that tab fails this way.
    return {
      why: /parent device is lost/i.test(String(e))
        ? 'Firefox refuses new WebGPU devices in a tab where a WebGPU page already ran (a Firefox bug). Open the page in a new tab.'
        : `requestDevice failed: ${e}`,
      retry: false,
    };
  }
  const failed = await presentFails(device, context);
  if (!failed) return { device, why: '', retry: false };
  console.warn(`[warn] gpu: ${name} can't draw to this page's canvas (${failed}); trying the other GPU`);
  device.destroy();
  return { why: `no GPU can draw to the canvas: ${failed}`, retry: true };
}

/**
 * Draws one frame to the canvas, the way the engine will (unorm canvas, sRGB
 * view), and says why it failed, or ''. In Chromium the canvas lives on the
 * GPU the browser draws the page with, and a device on the other GPU of a
 * dual-GPU machine can't import it: every frame fails, the page stays black.
 * @param {GPUDevice} device
 * @param {GPUCanvasContext} context
 */
async function presentFails(device, context) {
  const format = navigator.gpu.getPreferredCanvasFormat();
  const view = /** @type {GPUTextureFormat} */ (`${format}-srgb`);
  let lost = '';
  device.lost.then((info) => { lost = `device lost: ${info.message.split('\n')[0]}`; });
  /** @type {GPUErrorFilter[]} */
  const filters = ['validation', 'out-of-memory', 'internal'];
  filters.forEach((f) => device.pushErrorScope(f));
  context.configure({ device, format, viewFormats: [view], alphaMode: 'opaque' });
  const encoder = device.createCommandEncoder();
  encoder.beginRenderPass({
    colorAttachments: [{
      view: context.getCurrentTexture().createView({ format: view }),
      loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 1],
    }],
  }).end();
  device.queue.submit([encoder.finish()]);
  const errors = [];
  for (let i = 0; i < filters.length; i++) errors.push(await device.popErrorScope());
  await Promise.race([device.queue.onSubmittedWorkDone(), device.lost]);
  context.unconfigure();
  const first = errors.find(Boolean);
  return lost || (first ? first.message.split('\n')[0] : '');
}

/**
 * Gets the adapter and device up front: both are asynchronous, and the
 * engine's ek_gpu_init is not. Resolves either way; without WebGPU,
 * ek_js_gpu_init reports it and the engine stops cleanly.
 * @param {HTMLCanvasElement} canvas
 */
export async function createGpu(canvas) {
  /** @type {GPUDevice | null} */
  let device = null;
  let why = '';
  const context = /** @type {GPUCanvasContext | null} */ (canvas.getContext('webgpu'));
  if (!('gpu' in navigator) || !context) {
    why = 'navigator.gpu is missing: this browser has no WebGPU, or the page is not https/localhost';
  } else {
    // The discrete GPU first (?EK_GPU=integrated: the low-power one first),
    // then the other: on a dual-GPU machine the browser may draw the page
    // with a GPU whose canvases the other can't render to.
    const pick = new URLSearchParams(globalThis.location?.search ?? '').get('EK_GPU');
    /** @type {GPUPowerPreference[]} */
    const order = pick === 'integrated' ? ['low-power', 'high-performance'] : ['high-performance', 'low-power'];
    for (const powerPreference of order) {
      const got = await openDevice(powerPreference, context);
      if (got.device) {
        device = got.device;
        break;
      }
      why = got.why;
      if (!got.retry) break;
    }
  }
  if (device) {
    device.lost.then((info) => error(`device lost (${info.reason}): ${info.message}`));
    device.addEventListener('uncapturederror', (e) => error(/** @type {GPUUncapturedErrorEvent} */ (e).error.message));
  } else {
    error(why);
  }

  /** @type {WebAssembly.Memory | null} */
  let memory = null;
  /** @type {(GPUShaderModule | undefined)[]} */
  const shaders = [];
  /** @type {(GPURenderPipeline | undefined)[]} */
  const pipelines = [];
  /** @type {({ texture: GPUTexture, view: GPUTextureView } | undefined)[]} */
  const textures = [];
  // The depth slot's defaults: a 1x1 texture at depth 0, a greater-equal comparison sampler.
  /** @type {GPUTextureView | null} */
  let defaultDepthView = null;
  /** @type {GPUSampler | null} */
  let defaultCompare = null;
  // Group 1 bind groups by their 9 textures, group 2 by their 9 samplers, dropped
  // whenever a texture or a sampler goes away.
  /** @type {Map<string, GPUBindGroup>} */
  const textureGroups = new Map();
  /** @type {Map<string, GPUBindGroup>} */
  const samplerGroups = new Map();
  /** @type {(GPUSampler | undefined)[]} */
  const samplers = [];
  // Groups 1 and 2: textures and samplers (ek_gpu_bind_textures). Every pass
  // starts with a 1x1 white texture in every slot, for pipelines that never sample.
  /** @type {GPUBindGroupLayout | null} */
  let textureLayout = null;
  /** @type {GPUBindGroupLayout | null} */
  let samplerLayout = null;
  /** @type {GPUBindGroup | null} */
  let defaultTextureGroup = null;
  /** @type {GPUBindGroup | null} */
  let defaultSamplerGroup = null;
  let canvasSlot = -1;
  /**
   * A texture's copy on its way to the program. state: 0 not here yet, 1 mapped, 2 failed.
   * @typedef {{ state: number, width: number, height: number, stride: number, buffer: GPUBuffer | null }} Read
   */
  /** @type {(Read | undefined)[]} */
  const reads = [];
  // The per-draw bindings (ek_gpu.h): one transient buffer, bound at group 0
  // as a uniform (binding 0) and a read-only storage buffer (binding 1), both
  // with dynamic offsets. Every pipeline uses this layout.
  /** @type {GPUBuffer | null} */
  let transient = null;
  /** @type {GPUBindGroup | null} */
  let bindGroup = null;
  /** @type {GPUBindGroupLayout | null} */
  let bindLayout = null;
  // Storage buffers by slot, and the global ones (group 0 bindings 3 and 4;
  // an empty buffer until ek_js_gpu_set_global names one).
  /** @type {(GPUBuffer | undefined)[]} */
  const buffers = [];
  /** @type {GPUBuffer | null} */
  let emptyBuffer = null;
  /** @type {GPUBuffer[]} */
  const globals = [];
  let transientRange = { bytes: 0, uniform: 0, storage: 0 };
  /** @type {GPUPipelineLayout | null} */
  let pipelineLayout = null;
  /** @type {GPUTextureFormat} */
  let viewFormat = 'bgra8unorm-srgb';
  const decoder = new TextDecoder();
  const buffer = () => /** @type {WebAssembly.Memory} */ (memory).buffer;
  /** @param {number} ptr @param {number} len */
  // A private copy: TextDecoder refuses views of shared memory (threaded build).
  const str = (ptr, len) => decoder.decode(new Uint8Array(buffer()).slice(ptr, ptr + len));
  /** Whether queue.writeBuffer takes views of shared memory; checked once. */
  let writeShared = true;

  /** Group 0 over the transient buffer, with the global buffers as bindings 3 and 4. */
  function makeBindGroup() {
    const d = /** @type {GPUDevice} */ (device);
    const t = /** @type {GPUBuffer} */ (transient);
    bindGroup = d.createBindGroup({
      layout: /** @type {GPUBindGroupLayout} */ (bindLayout),
      entries: [
        { binding: 0, resource: { buffer: t, offset: 0, size: transientRange.uniform } },
        { binding: 1, resource: { buffer: t, offset: 0, size: transientRange.storage } },
        { binding: 2, resource: { buffer: t, offset: 0, size: transientRange.bytes } },
        { binding: 3, resource: { buffer: globals[0] } },
        { binding: 4, resource: { buffer: globals[1] } },
      ],
    });
  }

  /**
   * A queue write of wasm memory [ptr, ptr + size) into a buffer or texture,
   * copying out first where the browser refuses views of shared memory.
   * @param {(src: AllowSharedBufferSource, offset: number) => void} write
   * @param {number} ptr @param {number} size
   */
  function queueWrite(write, ptr, size) {
    if (writeShared) {
      try {
        write(buffer(), ptr);
        return;
      } catch (e) {
        if (!(e instanceof TypeError)) throw e;
        writeShared = false;
        console.warn('[warn] webgpu: queue writes refuse shared memory here; copying instead');
      }
    }
    write(new Uint8Array(buffer()).slice(ptr, ptr + size), 0);
  }

  // The frame's memory goes up through mapped blocks: a copy into each, then
  // a GPU copy into the transient buffer. queue.writeBuffer blocks the main
  // thread two to four times as long (Firefox: 5.8 ms for 6.4 MB against
  // 1.9; Chromium halves its frame rate at 24 MB). Blocks are small because
  // unmapping flushes the whole of one, used or not: a single 64 MB block
  // takes Firefox 50 ms a frame. A block is mapped again once the GPU is done
  // with it; those nobody has needed for a while go.
  const BLOCK = 2 << 20;
  const BLOCKS_FROM = 128 << 10; // smaller frames: writeBuffer, as fast and no block needed
  const BLOCK_IDLE = 600; // frames
  /** @type {{ buffer: GPUBuffer, frame: number }[]} */
  let freeBlocks = [];
  let frameCount = 0;

  /**
   * Puts wasm memory [ptr, ptr + size) at the start of target, before what the encoder records next.
   * @param {GPUCommandEncoder} encoder @param {GPUBuffer} target @param {number} ptr @param {number} size
   * @returns {GPUBuffer[]} the blocks used: map them again after the submit
   */
  function upload(encoder, target, ptr, size) {
    const d = /** @type {GPUDevice} */ (device);
    /** @type {GPUBuffer[]} */
    const used = [];
    if (size < BLOCKS_FROM) {
      queueWrite((src, at) => d.queue.writeBuffer(target, 0, src, at, size), ptr, size);
      return used;
    }
    for (let at = 0; at < size; at += BLOCK) {
      const n = Math.min(BLOCK, size - at);
      const block = freeBlocks.pop()?.buffer ??
        d.createBuffer({ size: BLOCK, usage: GPUBufferUsage.MAP_WRITE | GPUBufferUsage.COPY_SRC, mappedAtCreation: true });
      new Uint8Array(block.getMappedRange(0, n)).set(new Uint8Array(buffer(), ptr + at, n));
      block.unmap();
      encoder.copyBufferToBuffer(block, 0, target, at, n);
      used.push(block);
    }
    return used;
  }

  /** @param {GPUBuffer[]} used */
  function recycle(used) {
    const frame = ++frameCount;
    // A lost device rejects: the block is gone with it.
    for (const block of used) block.mapAsync(GPUMapMode.WRITE).then(() => freeBlocks.push({ buffer: block, frame }), () => {});
    // Taken from the end: the ones at the front are the longest unused.
    if (freeBlocks.length && frame - freeBlocks[0].frame > BLOCK_IDLE) freeBlocks.shift()?.buffer.destroy();
  }

  /**
   * Reports validation errors from the calls in fn, which WebGPU only
   * delivers asynchronously.
   * @param {string} what @param {() => void} fn
   */
  function checked(what, fn) {
    const d = /** @type {GPUDevice} */ (device);
    d.pushErrorScope('validation');
    fn();
    d.popErrorScope().then((e) => e && error(`${what}: ${e.message}`));
  }

  /**
   * @param {number} slot @param {number} x @param {number} y @param {number} width @param {number} height
   * @param {number} texelBytes @param {number} ptr
   */
  function writeTexture(slot, x, y, width, height, texelBytes, ptr, mipLevel = 0) {
    const d = /** @type {GPUDevice} */ (device);
    const t = textures[slot];
    if (!t) return;
    const destination = { texture: t.texture, mipLevel, origin: { x, y } };
    const bytesPerRow = width * texelBytes;
    queueWrite((src, offset) => d.queue.writeTexture(destination, src, { offset, bytesPerRow, rowsPerImage: height },
      [width, height]), ptr, bytesPerRow * height);
  }

  const imports = {
    /**
     * @param {number} slot @param {number} transparent
     * @param {number} transientBytes @param {number} uniformRange @param {number} storageRange
     */
    ek_js_gpu_init(slot, transparent, transientBytes, uniformRange, storageRange) {
      if (!device || !context) return -1;
      // Slack past the capacity, so a storage binding at any allocation's offset fits.
      transient = device.createBuffer({
        size: transientBytes + storageRange,
        usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.STORAGE | GPUBufferUsage.INDEX | GPUBufferUsage.COPY_DST,
      });
      const visibility = GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT;
      const layout = device.createBindGroupLayout({
        entries: [
          { binding: 0, visibility, buffer: { type: 'uniform', hasDynamicOffset: true } },
          { binding: 1, visibility, buffer: { type: 'read-only-storage', hasDynamicOffset: true } },
          { binding: 2, visibility, buffer: { type: 'read-only-storage' } },
          { binding: 3, visibility, buffer: { type: 'read-only-storage' } },
          { binding: 4, visibility, buffer: { type: 'read-only-storage' } },
        ],
      });
      bindLayout = layout;
      transientRange = { bytes: transientBytes, uniform: uniformRange, storage: storageRange };
      emptyBuffer = device.createBuffer({ size: 256, usage: GPUBufferUsage.STORAGE });
      for (let g = 0; g < GLOBALS; g++) globals[g] = emptyBuffer;
      makeBindGroup();
      /** @type {GPUBindGroupLayoutEntry[]} */
      const textureEntries = [];
      /** @type {GPUBindGroupLayoutEntry[]} */
      const samplerEntries = [];
      for (let i = 0; i < SLOTS; i++) {
        textureEntries.push({ binding: i, visibility, texture: { sampleType: 'float', viewDimension: '2d' } });
        samplerEntries.push({ binding: i, visibility, sampler: { type: 'filtering' } });
      }
      textureEntries.push({ binding: DEPTH_BINDING, visibility, texture: { sampleType: 'depth', viewDimension: '2d' } });
      samplerEntries.push({ binding: DEPTH_BINDING, visibility, sampler: { type: 'comparison' } });
      textureLayout = device.createBindGroupLayout({ entries: textureEntries });
      samplerLayout = device.createBindGroupLayout({ entries: samplerEntries });
      // WebGPU zero-fills new textures: depth 0.
      defaultDepthView = device.createTexture({
        size: [1, 1], format: 'depth32float', usage: GPUTextureUsage.TEXTURE_BINDING,
      }).createView();
      defaultCompare = device.createSampler({ compare: 'greater-equal' });
      const white = device.createTexture({
        size: [1, 1], format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST,
      });
      device.queue.writeTexture({ texture: white }, new Uint8Array([255, 255, 255, 255]), { bytesPerRow: 4 }, [1, 1]);
      const whiteView = white.createView();
      const defaultSampler = device.createSampler();
      /** @type {GPUBindGroupEntry[]} */
      const defaults = [];
      /** @type {GPUBindGroupEntry[]} */
      const defaultSamplers = [];
      for (let i = 0; i < SLOTS; i++) {
        defaults.push({ binding: i, resource: whiteView });
        defaultSamplers.push({ binding: i, resource: defaultSampler });
      }
      defaults.push({ binding: DEPTH_BINDING, resource: defaultDepthView });
      defaultSamplers.push({ binding: DEPTH_BINDING, resource: defaultCompare });
      defaultTextureGroup = device.createBindGroup({ layout: textureLayout, entries: defaults });
      defaultSamplerGroup = device.createBindGroup({ layout: samplerLayout, entries: defaultSamplers });
      pipelineLayout = device.createPipelineLayout({ bindGroupLayouts: [layout, textureLayout, samplerLayout] });
      // Canvases only take unorm formats; an sRGB view makes the hardware encode
      // like the Vulkan backend's sRGB swapchain.
      const format = navigator.gpu.getPreferredCanvasFormat();
      viewFormat = /** @type {GPUTextureFormat} */ (`${format}-srgb`);
      context.configure({
        device,
        format,
        viewFormats: [viewFormat],
        usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC,
        alphaMode: transparent ? 'premultiplied' : 'opaque',
      });
      canvasSlot = slot;
      return format === 'bgra8unorm' ? 0 : 1;
    },

    /** @param {number} slot @param {number} ptr @param {number} len */
    ek_js_gpu_shader_create(slot, ptr, len) {
      const d = /** @type {GPUDevice} */ (device);
      const code = str(ptr, len);
      /** @type {GPUShaderModule | undefined} */
      let module;
      checked(`shader ${slot}`, () => { module = d.createShaderModule({ code }); });
      /** @type {GPUShaderModule} */ (module).getCompilationInfo().then((info) => {
        for (const m of info.messages) {
          const text = `shader ${slot} line ${m.lineNum}:${m.linePos}: ${m.message}`;
          if (m.type === 'error') error(text);
          else console.warn(`[warn] webgpu: ${text}`);
        }
      });
      shaders[slot] = module;
      return 1;
    },
    /** @param {number} slot */
    ek_js_gpu_shader_destroy(slot) {
      shaders[slot] = undefined;
    },

    /**
     * @param {number} slot @param {number} vs @param {number} vsPtr @param {number} vsLen
     * @param {number} fsPlusOne @param {number} fsPtr @param {number} fsLen
     * @param {number} formatsPtr @param {number} formatCount @param {number} statePtr
     */
    ek_js_gpu_pipeline_create(slot, vs, vsPtr, vsLen, fsPlusOne, fsPtr, fsLen, formatsPtr, formatCount, statePtr) {
      const d = /** @type {GPUDevice} */ (device);
      const vertexModule = shaders[vs];
      const fragmentModule = fsPlusOne ? shaders[fsPlusOne - 1] : undefined;
      if (!vertexModule || (fsPlusOne && !fragmentModule)) return 0;
      const state = new Uint32Array(buffer(), statePtr, STATE.COUNT).slice();
      const stateFloats = new Float32Array(state.buffer);
      const blend = state[STATE.BLEND];
      const words = new Uint32Array(buffer(), formatsPtr, formatCount * 2);
      /** @type {GPUColorTargetState[]} */
      const targets = [];
      const blendState = BLEND[blend];
      for (let i = 0; i < formatCount; i++) {
        const format = /** @type {GPUTextureFormat} */ (str(words[i * 2], words[i * 2 + 1]));
        targets.push(blendState ? { format, blend: blendState } : { format });
      }
      /** @type {GPURenderPipelineDescriptor} */
      const desc = {
        layout: /** @type {GPUPipelineLayout} */ (pipelineLayout),
        vertex: { module: vertexModule, entryPoint: str(vsPtr, vsLen) },
        primitive: {
          topology: TOPOLOGY[state[STATE.TOPOLOGY]] ?? 'triangle-list',
          cullMode: CULL[state[STATE.CULL]] ?? 'none',
          frontFace: 'ccw',
        },
        multisample: { count: state[STATE.SAMPLES] || 1 },
      };
      if (fragmentModule) desc.fragment = { module: fragmentModule, entryPoint: str(fsPtr, fsLen), targets };
      if (state[STATE.DEPTH_FORMAT_LEN]) {
        desc.depthStencil = {
          format: /** @type {GPUTextureFormat} */ (str(state[STATE.DEPTH_FORMAT], state[STATE.DEPTH_FORMAT_LEN])),
          depthWriteEnabled: state[STATE.DEPTH_WRITE] !== 0,
          depthCompare: COMPARE[state[STATE.DEPTH_COMPARE]] ?? 'always',
          depthBias: Math.round(stateFloats[STATE.DEPTH_BIAS]),
          depthBiasSlopeScale: stateFloats[STATE.DEPTH_BIAS_SLOPE],
        };
      }
      /** @type {GPURenderPipeline | undefined} */
      let pipeline;
      checked(`pipeline ${slot}`, () => { pipeline = d.createRenderPipeline(desc); });
      pipelines[slot] = pipeline;
      return 1;
    },
    /** @param {number} slot */
    ek_js_gpu_pipeline_destroy(slot) {
      pipelines[slot] = undefined;
    },

    /**
     * @param {number} slot @param {number} width @param {number} height
     * @param {number} formatPtr @param {number} formatLen @param {number} renderTarget @param {number} samples
     * @param {number} mips
     */
    ek_js_gpu_texture_create(slot, width, height, formatPtr, formatLen, renderTarget, samples, mips) {
      const d = /** @type {GPUDevice} */ (device);
      const format = /** @type {GPUTextureFormat} */ (str(formatPtr, formatLen));
      const depth = format.startsWith('depth');
      // Multisampled targets live inside passes; depth textures are never written by the CPU.
      let usage = samples > 1 ? 0 : GPUTextureUsage.TEXTURE_BINDING | (depth ? 0 : GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC);
      if (renderTarget || samples > 1) usage |= GPUTextureUsage.RENDER_ATTACHMENT;
      /** @type {GPUTexture | undefined} */
      let texture;
      checked(`texture ${slot}`, () => {
        texture = d.createTexture({ size: [width, height], format, usage, sampleCount: samples || 1,
          mipLevelCount: mips || 1 });
      });
      if (!texture) return 0;
      textures[slot] = { texture, view: texture.createView() };
      return 1;
    },
    /**
     * @param {number} slot @param {number} level @param {number} x @param {number} y
     * @param {number} width @param {number} height @param {number} texelBytes @param {number} ptr
     */
    ek_js_gpu_texture_write(slot, level, x, y, width, height, texelBytes, ptr) {
      writeTexture(slot, x, y, width, height, texelBytes, ptr, level);
    },
    /** @param {number} slot @param {number} size */
    ek_js_gpu_buffer_create(slot, size) {
      const d = /** @type {GPUDevice} */ (device);
      /** @type {GPUBuffer | undefined} */
      let b;
      checked(`buffer ${slot}`, () => {
        b = d.createBuffer({ size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.INDEX | GPUBufferUsage.COPY_DST });
      });
      if (!b) return 0;
      buffers[slot] = b;
      return 1;
    },
    /** @param {number} slot @param {number} offset @param {number} ptr @param {number} size */
    ek_js_gpu_buffer_write(slot, offset, ptr, size) {
      const d = /** @type {GPUDevice} */ (device);
      const target = buffers[slot];
      if (target) queueWrite((src, at) => d.queue.writeBuffer(target, offset, src, at, size), ptr, size);
    },
    /** @param {number} slot */
    ek_js_gpu_buffer_destroy(slot) {
      buffers[slot]?.destroy();
      buffers[slot] = undefined;
    },
    /** @param {number} global @param {number} slotPlusOne */
    ek_js_gpu_set_global(global, slotPlusOne) {
      const b = slotPlusOne ? buffers[slotPlusOne - 1] : undefined;
      globals[global] = b ?? /** @type {GPUBuffer} */ (emptyBuffer);
      makeBindGroup();
    },
    /** @param {number} slot */
    ek_js_gpu_texture_destroy(slot) {
      textures[slot]?.texture.destroy();
      textures[slot] = undefined;
      textureGroups.clear();
    },
    /**
     * @param {number} slot @param {number} filter @param {number} wrap @param {number} compare
     * @param {number} mipmaps @param {number} anisotropy
     */
    ek_js_gpu_sampler_create(slot, filter, wrap, compare, mipmaps, anisotropy) {
      const d = /** @type {GPUDevice} */ (device);
      const f = filter === 1 ? 'nearest' : 'linear';
      const mode = WRAP[wrap] ?? 'clamp-to-edge';
      /** @type {GPUSamplerDescriptor} */
      const desc = {
        magFilter: f, minFilter: f, mipmapFilter: mipmaps ? f : 'nearest', addressModeU: mode, addressModeV: mode,
        addressModeW: mode, lodMaxClamp: mipmaps ? 32 : 0,
      };
      // WebGPU allows anisotropy only with every filter linear.
      if (mipmaps && anisotropy > 1 && f === 'linear') desc.maxAnisotropy = anisotropy;
      if (COMPARE[compare]) desc.compare = COMPARE[compare];
      samplers[slot] = d.createSampler(desc);
      return 1;
    },
    /** @param {number} slot */
    ek_js_gpu_sampler_destroy(slot) {
      samplers[slot] = undefined;
      samplerGroups.clear();
    },

    /**
     * @param {number} ptr @param {number} count
     * @param {number} transientPtr @param {number} transientUsed
     */
    ek_js_gpu_submit(ptr, count, transientPtr, transientUsed) {
      const d = /** @type {GPUDevice} */ (device);
      const words = new Uint32Array(buffer(), ptr, count);
      const floats = new Float32Array(buffer(), ptr, count);
      const encoder = d.createCommandEncoder();
      const blocks = transientUsed > 0 ? upload(encoder, /** @type {GPUBuffer} */ (transient), transientPtr, transientUsed) : [];
      /** @type {GPURenderPassEncoder | null} */
      let pass = null;
      /** @type {GPUTextureView | null} */
      let canvasView = null;
      let passWidth = 0;
      let passHeight = 0;
      // The pass's groups 1 and 2, so an unchanged one isn't set again.
      /** @type {GPUBindGroup | null} */
      let boundTextures = null;
      /** @type {GPUBindGroup | null} */
      let boundSamplers = null;
      /** @type {Read[]} */
      const mapped = [];
      const ints = new Int32Array(buffer(), ptr, count);

      for (let i = 0; i < count;) {
        switch (words[i++]) {
          case OP.PASS_BEGIN: {
            const colorCount = words[i++];
            /** @type {GPURenderPassColorAttachment[]} */
            const colorAttachments = [];
            for (let c = 0; c < colorCount; c++) {
              const slot = words[i++];
              /** @type {GPUTextureView} */
              let view;
              if (slot === canvasSlot) {
                const current = /** @type {GPUCanvasContext} */ (context).getCurrentTexture();
                canvasView ??= current.createView({ format: viewFormat });
                view = canvasView;
                passWidth = current.width;
                passHeight = current.height;
              } else {
                const t = textures[slot];
                if (!t) {
                  error(`pass target: texture slot ${slot} does not exist`);
                  return;
                }
                view = t.view;
                passWidth = t.texture.width;
                passHeight = t.texture.height;
              }
              /** @type {GPURenderPassColorAttachment} */
              const attachment = {
                view,
                loadOp: LOAD[words[i++]],
                storeOp: STORE[words[i++]],
                clearValue: { r: floats[i++], g: floats[i++], b: floats[i++], a: floats[i++] },
              };
              const resolve = words[i++];
              if (resolve) {
                if (resolve - 1 === canvasSlot) {
                  canvasView ??= /** @type {GPUCanvasContext} */ (context).getCurrentTexture().createView({ format: viewFormat });
                  attachment.resolveTarget = canvasView;
                } else {
                  const r = textures[resolve - 1];
                  if (!r) {
                    error(`pass resolve: texture slot ${resolve - 1} does not exist`);
                    return;
                  }
                  attachment.resolveTarget = r.view;
                }
              }
              colorAttachments.push(attachment);
            }
            /** @type {GPURenderPassDescriptor} */
            const passDesc = { colorAttachments };
            const depthSlot = words[i++];
            const depthLoad = LOAD[words[i++]];
            const depthStore = STORE[words[i++]];
            const depthClear = floats[i++];
            if (depthSlot) {
              const t = textures[depthSlot - 1];
              if (!t) {
                error(`pass depth: texture slot ${depthSlot - 1} does not exist`);
                return;
              }
              passDesc.depthStencilAttachment = {
                view: t.view, depthLoadOp: depthLoad, depthStoreOp: depthStore, depthClearValue: depthClear,
              };
              if (!colorCount) {
                passWidth = t.texture.width;
                passHeight = t.texture.height;
              }
            }
            // WebGPU's default viewport and scissor cover the attachments, as ek_gpu.h promises.
            pass = encoder.beginRenderPass(passDesc);
            // WebGPU wants every group of the layout set before a draw, even
            // ones the shader never reads; until ek_gpu_bind, offsets are 0.
            pass.setBindGroup(0, /** @type {GPUBindGroup} */ (bindGroup), [0, 0]);
            pass.setBindGroup(1, /** @type {GPUBindGroup} */ (defaultTextureGroup));
            pass.setBindGroup(2, /** @type {GPUBindGroup} */ (defaultSamplerGroup));
            boundTextures = defaultTextureGroup;
            boundSamplers = defaultSamplerGroup;
            break;
          }
          case OP.BIND_TEXTURES: {
            // Words: 8 textures, 8 samplers, the depth texture and the comparison sampler (handle + 1, 0: default).
            const depth = words[i + 2 * SLOTS];
            const compare = words[i + 2 * SLOTS + 1];
            const textureKey = words.subarray(i, i + SLOTS).join(',') + ',' + depth;
            let group = textureGroups.get(textureKey);
            if (!group) {
              /** @type {GPUBindGroupEntry[]} */
              const entries = [];
              let ok = true;
              for (let s = 0; s < SLOTS; s++) {
                const t = textures[words[i + s]];
                if (!t) ok = false;
                else entries.push({ binding: s, resource: t.view });
              }
              const depthView = depth ? textures[depth - 1]?.view : defaultDepthView;
              if (!depthView) ok = false;
              else entries.push({ binding: DEPTH_BINDING, resource: depthView });
              if (ok) {
                group = d.createBindGroup({ layout: /** @type {GPUBindGroupLayout} */ (textureLayout), entries });
                textureGroups.set(textureKey, group);
              }
            }
            const samplerKey = words.subarray(i + SLOTS, i + 2 * SLOTS).join(',') + ',' + compare;
            let samplerGroup = samplerGroups.get(samplerKey);
            if (!samplerGroup) {
              /** @type {GPUBindGroupEntry[]} */
              const entries = [];
              let ok = true;
              for (let s = 0; s < SLOTS; s++) {
                const sampler = samplers[words[i + SLOTS + s]];
                if (!sampler) ok = false;
                else entries.push({ binding: s, resource: sampler });
              }
              const compareSampler = compare ? samplers[compare - 1] : defaultCompare;
              if (!compareSampler) ok = false;
              else entries.push({ binding: DEPTH_BINDING, resource: compareSampler });
              if (ok) {
                samplerGroup = d.createBindGroup({ layout: /** @type {GPUBindGroupLayout} */ (samplerLayout), entries });
                samplerGroups.set(samplerKey, samplerGroup);
              }
            }
            const p = /** @type {GPURenderPassEncoder} */ (pass);
            if (group && group !== boundTextures) { p.setBindGroup(1, group); boundTextures = group; }
            if (samplerGroup && samplerGroup !== boundSamplers) { p.setBindGroup(2, samplerGroup); boundSamplers = samplerGroup; }
            i += 2 * SLOTS + 2;
            break;
          }
          case OP.SCISSOR: {
            // Clamped to the targets: WebGPU rejects a rectangle outside them.
            const x0 = Math.min(Math.max(ints[i], 0), passWidth);
            const y0 = Math.min(Math.max(ints[i + 1], 0), passHeight);
            const x1 = Math.min(Math.max(ints[i] + words[i + 2], 0), passWidth);
            const y1 = Math.min(Math.max(ints[i + 1] + words[i + 3], 0), passHeight);
            /** @type {GPURenderPassEncoder} */ (pass).setScissorRect(x0, y0, Math.max(x1 - x0, 0), Math.max(y1 - y0, 0));
            i += 4;
            break;
          }
          case OP.PASS_END:
            /** @type {GPURenderPassEncoder} */ (pass).end();
            pass = null;
            break;
          case OP.SET_PIPELINE: {
            const pipeline = pipelines[words[i++]];
            if (pipeline) /** @type {GPURenderPassEncoder} */ (pass).setPipeline(pipeline);
            break;
          }
          case OP.BIND:
            /** @type {GPURenderPassEncoder} */ (pass).setBindGroup(0, /** @type {GPUBindGroup} */ (bindGroup),
              [words[i], words[i + 1]]);
            i += 2;
            break;
          case OP.UPLOAD_TEXTURE:
            writeTexture(words[i], words[i + 1], words[i + 2], words[i + 3], words[i + 4], words[i + 5],
              transientPtr + words[i + 6]);
            i += 7;
            break;
          case OP.UPLOAD_BUFFER: {
            const target = buffers[words[i]];
            const offset = words[i + 1];
            const from = transientPtr + words[i + 2];
            const size = words[i + 3];
            if (target) queueWrite((src, at) => d.queue.writeBuffer(target, offset, src, at, size), from, size);
            i += 4;
            break;
          }
          case OP.DRAW:
            /** @type {GPURenderPassEncoder} */ (pass).draw(words[i], words[i + 1], words[i + 2], words[i + 3]);
            i += 4;
            break;
          case OP.SET_INDEX: {
            const b = words[i] ? buffers[words[i] - 1] : transient;
            if (b) /** @type {GPURenderPassEncoder} */ (pass).setIndexBuffer(b, INDEX[words[i + 2]] ?? 'uint32', words[i + 1]);
            i += 3;
            break;
          }
          case OP.VIEWPORT: {
            const x0 = Math.min(Math.max(ints[i], 0), passWidth);
            const y0 = Math.min(Math.max(ints[i + 1], 0), passHeight);
            const w = Math.max(Math.min(words[i + 2], passWidth - x0), 1);
            const h = Math.max(Math.min(words[i + 3], passHeight - y0), 1);
            /** @type {GPURenderPassEncoder} */ (pass).setViewport(x0, y0, w, h, 0, 1);
            i += 4;
            break;
          }
          case OP.DRAW_INDEXED:
            /** @type {GPURenderPassEncoder} */ (pass).drawIndexed(words[i], words[i + 1], words[i + 2], ints[i + 3], 0);
            i += 4;
            break;
          case OP.READ: {
            const slot = words[i++];
            const from = words[i++];
            const texture = from === canvasSlot ? /** @type {GPUCanvasContext} */ (context).getCurrentTexture() : textures[from]?.texture;
            if (!texture) {
              reads[slot] = { state: 2, width: 0, height: 0, stride: 0, buffer: null };
              break;
            }
            const stride = (texture.width * 4 + 255) & ~255; // copies want rows 256 apart
            const copy = d.createBuffer({ size: stride * texture.height, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
            encoder.copyTextureToBuffer({ texture }, { buffer: copy, bytesPerRow: stride }, [texture.width, texture.height]);
            const read = { state: 0, width: texture.width, height: texture.height, stride, buffer: copy };
            reads[slot]?.buffer?.destroy();
            reads[slot] = read;
            mapped.push(read);
            break;
          }
          default:
            error(`unknown command ${words[i - 1]} at word ${i - 1}`);
            return;
        }
      }
      d.queue.submit([encoder.finish()]);
      recycle(blocks);
      for (const read of mapped) {
        /** @type {GPUBuffer} */ (read.buffer).mapAsync(GPUMapMode.READ).then(() => { read.state = 1; }, () => { read.state = 2; });
      }
    },

    /** @param {number} slot @param {number} widthPtr @param {number} heightPtr */
    ek_js_gpu_read_poll(slot, widthPtr, heightPtr) {
      const read = reads[slot];
      if (!read) return 2;
      if (read.state === 1) {
        new Uint32Array(buffer(), widthPtr, 1)[0] = read.width;
        new Uint32Array(buffer(), heightPtr, 1)[0] = read.height;
      }
      return read.state;
    },
    /** @param {number} slot @param {number} ptr */
    ek_js_gpu_read_take(slot, ptr) {
      const read = reads[slot];
      if (!read?.buffer || read.state !== 1) return 0;
      const from = new Uint8Array(read.buffer.getMappedRange());
      const to = new Uint8Array(buffer(), ptr, read.width * read.height * 4);
      for (let y = 0; y < read.height; y++) to.set(from.subarray(y * read.stride, y * read.stride + read.width * 4), y * read.width * 4);
      read.buffer.destroy();
      reads[slot] = undefined;
      return 1;
    },
    /** @param {number} slot */
    ek_js_gpu_read_free(slot) {
      reads[slot]?.buffer?.destroy();
      reads[slot] = undefined;
    },
  };

  return {
    imports,
    /** Why there is no device ('' when there is one), for the page to show. */
    why,
    /** @param {WebAssembly.Memory} wasmMemory the module's memory (imported when threaded) */
    bind(wasmMemory) {
      memory = wasmMemory;
    },
  };
}
