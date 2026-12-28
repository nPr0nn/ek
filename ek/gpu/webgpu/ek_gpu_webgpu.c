// WebGPU backend: browsers. The JS side (js/ek_gpu_webgpu.js) owns the
// GPUDevice and every GPU object; C keeps the handles, and records each frame
// as a stream of u32 words that JS decodes and submits in one call.
//
// Getting the adapter and device is asynchronous in the browser, so JS does
// it before the engine starts and ek_gpu_init only binds to them.

#define EK_WEBGPU_IMPORT(name) __attribute__((import_module("env"), import_name(#name)))

// -1: no WebGPU. Otherwise the canvas format: 0 bgra8unorm, 1 rgba8unorm.
// The sizes set up the per-draw bindings (ek_gpu.h): the transient buffer's
// capacity and the uniform and storage binding ranges.
EK_WEBGPU_IMPORT(ek_js_gpu_init)
s32 ek_js_gpu_init(u32 canvas_slot, u32 transparent, u32 transient_bytes, u32 uniform_range, u32 storage_range);
EK_WEBGPU_IMPORT(ek_js_gpu_shader_create) u32 ek_js_gpu_shader_create(u32 slot, const u8 *code, u32 len);
EK_WEBGPU_IMPORT(ek_js_gpu_shader_destroy) void ek_js_gpu_shader_destroy(u32 slot);
// formats: pairs of (pointer, length) naming each color target's format.
// fragment_slot counts from 1 (0: no fragment stage). state: EK_WG_STATE_*.
EK_WEBGPU_IMPORT(ek_js_gpu_pipeline_create)
u32 ek_js_gpu_pipeline_create(u32 slot, u32 vertex_slot, const c8 *vertex_entry, u32 vertex_len, u32 fragment_slot,
                              const c8 *fragment_entry, u32 fragment_len, const u32 *formats, u32 format_count,
                              const u32 *state);
EK_WEBGPU_IMPORT(ek_js_gpu_compute_pipeline_create)
u32 ek_js_gpu_compute_pipeline_create(u32 slot, u32 shader_slot, const c8 *entry, u32 entry_len);
EK_WEBGPU_IMPORT(ek_js_gpu_pipeline_destroy) void ek_js_gpu_pipeline_destroy(u32 slot);
// Textures: slot, size, format name, whether it can be a render target, sample count, levels.
EK_WEBGPU_IMPORT(ek_js_gpu_texture_create)
void ek_js_gpu_texture_create(u32 slot, u32 width, u32 height, const c8 *format, u32 format_len, u32 render_target,
                             u32 samples, u32 mips);
EK_WEBGPU_IMPORT(ek_js_gpu_texture_write)
void ek_js_gpu_texture_write(u32 slot, u32 level, u32 x, u32 y, u32 width, u32 height, u32 texel_bytes, const void *texels);
EK_WEBGPU_IMPORT(ek_js_gpu_texture_destroy) void ek_js_gpu_texture_destroy(u32 slot);
// filter: 0 linear, 1 nearest; wrap: 0 clamp, 1 repeat, 2 mirror; compare: ek_gpu_compare_t; mipmaps;
// anisotropy (0 or 1: off).
EK_WEBGPU_IMPORT(ek_js_gpu_sampler_create)
u32 ek_js_gpu_sampler_create(u32 slot, u32 filter, u32 wrap, u32 compare, u32 mipmaps, u32 anisotropy);
EK_WEBGPU_IMPORT(ek_js_gpu_sampler_destroy) void ek_js_gpu_sampler_destroy(u32 slot);
// Storage buffers (zeroed), and the ones group 0 bindings 3 and 4 show (0:
// none, an empty buffer); buffer slots count from 1 here.
EK_WEBGPU_IMPORT(ek_js_gpu_buffer_create) void ek_js_gpu_buffer_create(u32 slot, u32 size);
EK_WEBGPU_IMPORT(ek_js_gpu_buffer_grow) void ek_js_gpu_buffer_grow(u32 slot, u32 size);
EK_WEBGPU_IMPORT(ek_js_gpu_buffer_destroy) void ek_js_gpu_buffer_destroy(u32 slot);
EK_WEBGPU_IMPORT(ek_js_gpu_buffer_write) void ek_js_gpu_buffer_write(u32 slot, u32 offset, const void *data, u32 size);
EK_WEBGPU_IMPORT(ek_js_gpu_set_global) void ek_js_gpu_set_global(u32 global, u32 slot_plus_one);
// Uploads transient[0, transient_used) to the GPU's transient buffer, then
// decodes and submits the command words.
EK_WEBGPU_IMPORT(ek_js_gpu_submit)
void ek_js_gpu_submit(const u32 *words, u32 count, const u8 *transient, u32 transient_used);

// The GPU time of a recent frame's passes (ms), 0 without timestamp queries.
EK_WEBGPU_IMPORT(ek_js_gpu_frame_time) f64 ek_js_gpu_frame_time(void);
EK_WEBGPU_IMPORT(ek_js_gpu_zone_time) f64 ek_js_gpu_zone_time(u32 zone); // its part in one zone's dispatches

// What only the page knows of ek_gpu_memory: the bytes of the blocks that carry transient memory over; how many buffers
// and textures there was no room for; whether the device is lost.
EK_WEBGPU_IMPORT(ek_js_gpu_blocks) u32 ek_js_gpu_blocks(void);
EK_WEBGPU_IMPORT(ek_js_gpu_refused) u32 ek_js_gpu_refused(void);
EK_WEBGPU_IMPORT(ek_js_gpu_lost) u32 ek_js_gpu_lost(void);

// Texture reads. poll: 0 not yet, 1 ready, 2 failed; take copies the rows out (as they are in the texture) and frees.
EK_WEBGPU_IMPORT(ek_js_gpu_read_poll) u32 ek_js_gpu_read_poll(u32 slot, u32 *width, u32 *height);
EK_WEBGPU_IMPORT(ek_js_gpu_read_take) u32 ek_js_gpu_read_take(u32 slot, u8 *rows);
EK_WEBGPU_IMPORT(ek_js_gpu_read_free) void ek_js_gpu_read_free(u32 slot);

#define EK_WG_MAX_SHADERS 256u
#define EK_WG_MAX_PIPELINES 256u
#define EK_WG_MAX_TEXTURES EK_GPU_MAX_TEXTURES
#define EK_WG_MAX_SAMPLERS 64u
#define EK_WG_MAX_BUFFERS 64u
#define EK_WG_MAX_ENTRY_NAME 64u
#define EK_WG_COMMAND_WORDS 65536u

// Pipeline state words for ek_js_gpu_pipeline_create, in this order.
enum {
  EK_WG_STATE_BLEND,          // ek_gpu_blend_t
  EK_WG_STATE_DEPTH_FORMAT,   // pointer to the depth format's name (0: no depth)
  EK_WG_STATE_DEPTH_FORMAT_LEN,
  EK_WG_STATE_DEPTH_COMPARE,  // ek_gpu_compare_t
  EK_WG_STATE_DEPTH_WRITE,
  EK_WG_STATE_CULL,           // ek_gpu_cull_t
  EK_WG_STATE_TOPOLOGY,       // ek_gpu_topology_t
  EK_WG_STATE_SAMPLES,
  EK_WG_STATE_DEPTH_BIAS,     // f32 bits
  EK_WG_STATE_DEPTH_BIAS_SLOPE, // f32 bits
  EK_WG_STATE_COUNT
};

// The command stream; js/ek_gpu_webgpu.js decodes the same ops.
enum {
  // color_count, then per color: texture slot, load, store, r, g, b, a (f32
  // bits), resolve slot + 1 (0: none); then depth slot + 1 (0: none), load,
  // store, clear (f32 bits).
  EK_WG_OP_PASS_BEGIN = 1,
  EK_WG_OP_PASS_END = 2,
  EK_WG_OP_SET_PIPELINE = 3, // pipeline slot
  EK_WG_OP_DRAW = 4,         // vertex_count, instance_count, first_vertex, first_instance
  EK_WG_OP_BIND = 5,         // uniform offset, storage offset (into the transient buffer)
  // EK_GPU_TEXTURE_SLOTS texture slots, as many sampler slots, then the depth
  // texture, comparison sampler and EK_GPU_RAW_SLOTS raw texture slots + 1 (0:
  // the defaults)
  EK_WG_OP_BIND_TEXTURES = 6,
  EK_WG_OP_SCISSOR = 7,      // x, y (s32 bits), width, height
  // In-frame uploads. Textures: queue writes from wasm memory (the transient
  // block) as JS decodes them, before the frame's commands are submitted.
  // Buffers: copies on the GPU from the transient buffer, which has the bytes.
  EK_WG_OP_UPLOAD_TEXTURE = 8, // slot, x, y, width, height, texel bytes, transient offset
  EK_WG_OP_UPLOAD_BUFFER = 9,  // slot, offset, transient offset, size
  EK_WG_OP_SET_INDEX = 10,     // buffer slot + 1 (0: transient memory), offset, ek_gpu_index_t
  EK_WG_OP_DRAW_INDEXED = 11,  // index_count, instance_count, first_index, base_vertex (s32 bits)
  EK_WG_OP_VIEWPORT = 12,      // x, y (s32 bits), width, height
  EK_WG_OP_READ = 13,          // read slot, texture slot (the canvas's: the canvas)
  EK_WG_OP_BIND_BUFFERS = 14,  // EK_GPU_BOUND_BUFFERS buffer slots + 1 (0: none)
  EK_WG_OP_DISPATCH = 15,      // x, y, z workgroups (or 0, a buffer, where in it x, y, z are), the zone it is timed as
  EK_WG_OP_READ_BUFFER = 16,   // read slot, buffer slot, offset, size
};

typedef struct {
  u32 width, height;
  ek_gpu_format_t format;
  u32 samples;
  u32 mips;
} ek_wg_texture_t;

struct ek_gpu_cmd {
  ek_gpu_t *gpu;
  u32 *words;
  u32 count;
  bool in_pass;
  u32 zone; // what the next dispatches are timed as (ek_gpu_zone)
  // Transient memory lives in wasm memory; ek_gpu_frame_end hands the used
  // part to JS, which writes it into the GPU buffer before the commands run.
  // One staging block is enough: WebGPU orders queue writes before later
  // submits, so the next frame's writes can't reach a frame still running.
  u8 *transient;
  sp_atomic_u64_t transient_used;
};

struct ek_gpu {
  ek_gpu_format_t format;
  ek_gpu_texture_h canvas; // the canvas's current texture, whichever it is this frame
  bool in_frame;
  ek_gpu_cmd_t cmd;
  ek_pool_t shader_pool;
  ek_pool_t pipeline_pool;
  bool pipeline_compute[EK_WG_MAX_PIPELINES]; // by slot
  ek_pool_t texture_pool;
  ek_pool_t sampler_pool;
  ek_wg_texture_t *textures; // by slot
  ek_pool_t buffer_pool;
  u64 *buffer_sizes;       // by slot
  ek_gpu_buffer_h global[EK_GPU_GLOBAL_BUFFERS]; // set for the next frame
  u32 global_sent[EK_GPU_GLOBAL_BUFFERS];        // what JS has (slot + 1, 0: none)
  // Destroys while a frame is open wait until ek_gpu_frame_end submits cmd->words.
  ek_gpu_texture_h dead_textures[64];
  u32 dead_texture_count;
  ek_gpu_buffer_h dead_buffers[64];
  u32 dead_buffer_count;
  struct {
    ek_gpu_texture_h texture;
    ek_gpu_buffer_h source; // a buffer read: source_size bytes from source_offset
    u32 source_offset, source_size;
    u32 state; // 0 free, 1 asked, 2 with JS, 3 failed
    u32 generation;
    u32 width, height;
    bool window;
  } reads[EK_GPU_READS];
  ek_gpu_memory_t memory; // but for what the page knows
  u64 most;               // ek_gpu_desc_t.most
  u32 bindless_warned; // bitmask: one warning per bindless call that reached WebGPU
};

static const c8 *ek_wg_format_name(ek_gpu_format_t format) {
  switch (format) {
    case EK_GPU_FORMAT_RGBA8_UNORM: return "rgba8unorm";
    case EK_GPU_FORMAT_RGBA8_SRGB:  return "rgba8unorm-srgb";
    case EK_GPU_FORMAT_BGRA8_UNORM: return "bgra8unorm";
    case EK_GPU_FORMAT_BGRA8_SRGB:  return "bgra8unorm-srgb";
    case EK_GPU_FORMAT_R8_UNORM:    return "r8unorm";
    case EK_GPU_FORMAT_RGBA16_FLOAT:  return "rgba16float";
    case EK_GPU_FORMAT_DEPTH32_FLOAT: return "depth32float";
    case EK_GPU_FORMAT_UNDEFINED:   break;
  }
  return NULL;
}

static void ek_wg_emit(ek_gpu_cmd_t *cmd, u32 word) {
  if (cmd->count == EK_WG_COMMAND_WORDS) {
    EK_FATAL("gpu", "a frame recorded more than {} command words", sp_fmt_uint(EK_WG_COMMAND_WORDS));
  }
  cmd->words[cmd->count++] = word;
}

static void ek_wg_emit_f32(ek_gpu_cmd_t *cmd, f32 value) {
  u32 bits;
  EK_MEM_COPY(&bits, &value, sizeof(bits));
  ek_wg_emit(cmd, bits);
}

ek_gpu_t *ek_gpu_init(ek_arena_t *arena, ek_arena_t *scratch, const ek_gpu_desc_t *desc) {
  (void)scratch;
  if (desc->window.kind != EK_NATIVE_WINDOW_WEB) {
    EK_LOG(EK_LOG_ERROR, "gpu", "the WebGPU backend draws to the page's canvas only");
    return NULL;
  }
  if (desc->device.len) {
    EK_LOG(EK_LOG_WARN, "gpu", "EK_GPU={}: the browser picks the GPU; ignoring", sp_fmt_str(desc->device));
  }

  ek_temp_t undo = ek_temp_begin(arena);
  ek_gpu_t *gpu = EK_PUSH(arena, ek_gpu_t);
  ek_pool_init(&gpu->shader_pool, arena, EK_WG_MAX_SHADERS);
  ek_pool_init(&gpu->pipeline_pool, arena, EK_WG_MAX_PIPELINES);
  ek_pool_init(&gpu->texture_pool, arena, EK_WG_MAX_TEXTURES);
  ek_pool_init(&gpu->sampler_pool, arena, EK_WG_MAX_SAMPLERS);
  gpu->textures = EK_PUSH_ARRAY(arena, ek_wg_texture_t, EK_WG_MAX_TEXTURES);
  ek_pool_init(&gpu->buffer_pool, arena, EK_WG_MAX_BUFFERS);
  gpu->buffer_sizes = EK_PUSH_ARRAY(arena, u64, EK_WG_MAX_BUFFERS);
  gpu->cmd = (ek_gpu_cmd_t){
    .gpu = gpu,
    .words = EK_PUSH_ARRAY(arena, u32, EK_WG_COMMAND_WORDS),
    .transient = ek_arena_push(arena, EK_GPU_TRANSIENT_BYTES, EK_GPU_TRANSIENT_ALIGN),
  };
  gpu->canvas = (ek_gpu_texture_h){ ek_pool_alloc(&gpu->texture_pool) };

  // The canvas is configured with an sRGB view, so colours match the Vulkan
  // backend's sRGB swapchain.
  s32 format = ek_js_gpu_init(ek_handle_index(gpu->canvas.v), desc->transparent, (u32)EK_GPU_TRANSIENT_BYTES,
                              EK_GPU_UNIFORM_RANGE, (u32)EK_GPU_STORAGE_RANGE);
  if (format < 0) {
    EK_LOG(EK_LOG_ERROR, "gpu", "this browser has no WebGPU (see the page or the console for why)");
    ek_temp_end(undo);
    return NULL;
  }
  gpu->most = desc->most;
  gpu->format = format == 0 ? EK_GPU_FORMAT_BGRA8_SRGB : EK_GPU_FORMAT_RGBA8_SRGB;
  EK_LOG(EK_LOG_INFO, "gpu", "WebGPU, canvas format {}", sp_fmt_cstr(ek_wg_format_name(gpu->format)));
  return gpu;
}

void ek_gpu_shutdown(ek_gpu_t *gpu) {
  *gpu = (ek_gpu_t){0}; // JS drops its objects with the page
}

ek_gpu_shader_h ek_gpu_shader_create(ek_gpu_t *gpu, const ek_gpu_shader_desc_t *desc) {
  if (!desc->code.len || desc->code.len > UINT32_MAX) {
    EK_LOG(EK_LOG_ERROR, "gpu", "shader code is empty or too large ({} bytes)", sp_fmt_uint(desc->code.len));
    return (ek_gpu_shader_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->shader_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "shader pool full ({} shaders)", sp_fmt_uint(EK_WG_MAX_SHADERS));
    return (ek_gpu_shader_h){0};
  }
  // Compile errors arrive later, from JS, as error logs.
  if (!ek_js_gpu_shader_create(ek_handle_index(handle), desc->code.data, (u32)desc->code.len)) {
    ek_pool_free(&gpu->shader_pool, handle);
    return (ek_gpu_shader_h){0};
  }
  return (ek_gpu_shader_h){ handle };
}

void ek_gpu_shader_destroy(ek_gpu_t *gpu, ek_gpu_shader_h shader) {
  if (!shader.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->shader_pool, shader.v));
  ek_js_gpu_shader_destroy(ek_handle_index(shader.v));
  ek_pool_free(&gpu->shader_pool, shader.v);
}

static u32 ek_wg_f32_bits(f32 value) {
  u32 bits;
  sp_mem_copy(&bits, &value, sizeof(bits));
  return bits;
}

static void ek_wg_warn_bindless(ek_gpu_t *gpu, u32 bit, const c8 *what) {
  if (gpu->bindless_warned & bit) return;
  gpu->bindless_warned |= bit;
  EK_LOG(EK_LOG_WARN, "gpu", "{}: WebGPU has no bindless textures; check ek_gpu_bindless() and fall back to 8-slot binding",
         sp_fmt_cstr(what));
}

ek_gpu_pipeline_h ek_gpu_pipeline_create(ek_gpu_t *gpu, const ek_gpu_pipeline_desc_t *desc) {
  if (desc->bindless) ek_wg_warn_bindless(gpu, 1u << 0, "ek_gpu_pipeline_create(.bindless)");
  const ek_gpu_stage_t *stages[2] = { &desc->vertex, &desc->fragment };
  bool has_depth = desc->depth_format != EK_GPU_FORMAT_UNDEFINED;
  if (has_depth && !ek_gpu_format_is_depth(desc->depth_format)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline depth format is not a depth format");
    return (ek_gpu_pipeline_h){0};
  }
  u32 samples = desc->samples ? desc->samples : 1u;
  if (samples != 1 && samples != 4) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline sample count {}: 1 or 4", sp_fmt_uint(samples));
    return (ek_gpu_pipeline_h){0};
  }
  bool fragment = desc->fragment.shader.v || desc->color_count; // none: depth only
  for (u32 i = 0; i < (fragment ? 2u : 1u); i++) {
    if (!ek_pool_alive(&gpu->shader_pool, stages[i]->shader.v)) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline {} shader is not a live shader", sp_fmt_cstr(i == 0 ? "vertex" : "fragment"));
      return (ek_gpu_pipeline_h){0};
    }
    if (stages[i]->entry.len == 0 || stages[i]->entry.len >= EK_WG_MAX_ENTRY_NAME) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline entry point name must be 1 to {} bytes", sp_fmt_uint(EK_WG_MAX_ENTRY_NAME - 1));
      return (ek_gpu_pipeline_h){0};
    }
  }
  if ((desc->color_count == 0 && !has_depth) || desc->color_count > EK_GPU_MAX_COLOR_TARGETS) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline needs 1 to {} color targets, or 0 and depth", sp_fmt_uint(EK_GPU_MAX_COLOR_TARGETS));
    return (ek_gpu_pipeline_h){0};
  }
  u32 formats[EK_GPU_MAX_COLOR_TARGETS * 2];
  for (u32 i = 0; i < desc->color_count; i++) {
    const c8 *name = ek_wg_format_name(desc->color_formats[i]);
    if (!name) {
      EK_LOG(EK_LOG_ERROR, "gpu", "pipeline color target {} has no format", sp_fmt_uint(i));
      return (ek_gpu_pipeline_h){0};
    }
    sp_str_t s = sp_cstr_as_str(name);
    formats[i * 2] = (u32)(uintptr_t)s.data;
    formats[i * 2 + 1] = s.len;
  }

  u32 handle = ek_pool_alloc(&gpu->pipeline_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline pool full ({} pipelines)", sp_fmt_uint(EK_WG_MAX_PIPELINES));
    return (ek_gpu_pipeline_h){0};
  }
  sp_str_t depth_name = has_depth ? sp_cstr_as_str(ek_wg_format_name(desc->depth_format)) : (sp_str_t){0};
  u32 state[EK_WG_STATE_COUNT] = {
    [EK_WG_STATE_BLEND] = (u32)desc->blend,
    [EK_WG_STATE_DEPTH_FORMAT] = (u32)(uintptr_t)depth_name.data,
    [EK_WG_STATE_DEPTH_FORMAT_LEN] = depth_name.len,
    [EK_WG_STATE_DEPTH_COMPARE] = (u32)desc->depth_compare,
    [EK_WG_STATE_DEPTH_WRITE] = desc->depth_write,
    [EK_WG_STATE_CULL] = (u32)desc->cull,
    [EK_WG_STATE_TOPOLOGY] = (u32)desc->topology,
    [EK_WG_STATE_SAMPLES] = samples,
    [EK_WG_STATE_DEPTH_BIAS] = ek_wg_f32_bits(desc->depth_bias),
    [EK_WG_STATE_DEPTH_BIAS_SLOPE] = ek_wg_f32_bits(desc->depth_bias_slope),
  };
  gpu->pipeline_compute[ek_handle_index(handle)] = false;
  u32 ok = ek_js_gpu_pipeline_create(ek_handle_index(handle), ek_handle_index(desc->vertex.shader.v),
                                     desc->vertex.entry.data, desc->vertex.entry.len,
                                     fragment ? ek_handle_index(desc->fragment.shader.v) + 1u : 0u,
                                     desc->fragment.entry.data, desc->fragment.entry.len, formats, desc->color_count,
                                     state);
  if (!ok) {
    ek_pool_free(&gpu->pipeline_pool, handle);
    return (ek_gpu_pipeline_h){0};
  }
  return (ek_gpu_pipeline_h){ handle };
}

ek_gpu_pipeline_h ek_gpu_compute_pipeline_create(ek_gpu_t *gpu, const ek_gpu_compute_desc_t *desc) {
  if (!ek_pool_alive(&gpu->shader_pool, desc->compute.shader.v)) {
    EK_LOG(EK_LOG_ERROR, "gpu", "compute pipeline shader is not a live shader");
    return (ek_gpu_pipeline_h){0};
  }
  if (desc->compute.entry.len == 0 || desc->compute.entry.len >= EK_WG_MAX_ENTRY_NAME) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline entry point name must be 1 to {} bytes", sp_fmt_uint(EK_WG_MAX_ENTRY_NAME - 1));
    return (ek_gpu_pipeline_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->pipeline_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "pipeline pool full ({} pipelines)", sp_fmt_uint(EK_WG_MAX_PIPELINES));
    return (ek_gpu_pipeline_h){0};
  }
  if (!ek_js_gpu_compute_pipeline_create(ek_handle_index(handle), ek_handle_index(desc->compute.shader.v),
                                         desc->compute.entry.data, desc->compute.entry.len)) {
    ek_pool_free(&gpu->pipeline_pool, handle);
    return (ek_gpu_pipeline_h){0};
  }
  gpu->pipeline_compute[ek_handle_index(handle)] = true;
  return (ek_gpu_pipeline_h){ handle };
}

// WebGPU keeps an object alive while queued work uses it, so this needs no wait.
void ek_gpu_pipeline_destroy(ek_gpu_t *gpu, ek_gpu_pipeline_h pipeline) {
  if (!pipeline.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->pipeline_pool, pipeline.v));
  ek_js_gpu_pipeline_destroy(ek_handle_index(pipeline.v));
  gpu->pipeline_compute[ek_handle_index(pipeline.v)] = false;
  ek_pool_free(&gpu->pipeline_pool, pipeline.v);
}

ek_gpu_memory_t ek_gpu_memory(const ek_gpu_t *gpu) {
  ek_gpu_memory_t m = gpu->memory;
  m.refused += ek_js_gpu_refused();
  m.lost = ek_js_gpu_lost();
  return m;
}

static void ek_wg_count(ek_gpu_t *gpu) {
  ek_gpu_memory_t *m = &gpu->memory;
  m->uploads = EK_GPU_TRANSIENT_BYTES + EK_GPU_STORAGE_RANGE + ek_js_gpu_blocks();
  m->peak = EK_MAX(m->peak, m->buffers + m->textures + m->uploads);
}

// Whether there may be so much more; if so it is counted.
static bool ek_wg_take(ek_gpu_t *gpu, u64 *sort, u64 bytes) {
  if (gpu->most && gpu->memory.buffers + gpu->memory.textures + bytes > gpu->most) {
    gpu->memory.refused++;
    return false;
  }
  *sort += bytes;
  ek_wg_count(gpu);
  return true;
}

static u64 ek_wg_texture_bytes(const ek_wg_texture_t *t) {
  u64 bytes = 0;
  for (u32 i = 0; i < t->mips; i++) bytes += (u64)EK_MAX(t->width >> i, 1u) * EK_MAX(t->height >> i, 1u);
  return bytes * t->samples * ek_gpu_format_bytes(t->format);
}

ek_gpu_texture_h ek_gpu_texture_create(ek_gpu_t *gpu, const ek_gpu_texture_desc_t *desc) {
  const c8 *name = ek_wg_format_name(desc->format);
  if (!name || !desc->width || !desc->height || desc->width > 8192 || desc->height > 8192) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture {}x{}: bad size or format", sp_fmt_uint(desc->width), sp_fmt_uint(desc->height));
    return (ek_gpu_texture_h){0};
  }
  u32 samples = desc->samples ? desc->samples : 1u;
  if (samples != 1 && samples != 4) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture sample count {}: 1 or 4", sp_fmt_uint(samples));
    return (ek_gpu_texture_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->texture_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture pool full ({} textures)", sp_fmt_uint(EK_WG_MAX_TEXTURES));
    return (ek_gpu_texture_h){0};
  }
  u32 slot = ek_handle_index(handle);
  sp_str_t format = sp_cstr_as_str(name);
  bool target = (desc->usage & EK_GPU_TEXTURE_RENDER_TARGET) || ek_gpu_format_is_depth(desc->format);
  u32 mips = desc->mip_count ? desc->mip_count : 1u;
  if (mips > ek_gpu_mip_count(desc->width, desc->height) || (mips > 1 && (target || samples > 1))) {
    EK_LOG(EK_LOG_ERROR, "gpu", "texture {}x{} with {} levels: too many, or a render target", sp_fmt_uint(desc->width),
           sp_fmt_uint(desc->height), sp_fmt_uint(mips));
    ek_pool_free(&gpu->texture_pool, handle);
    return (ek_gpu_texture_h){0};
  }
  const ek_wg_texture_t made = { desc->width, desc->height, desc->format, samples, mips };
  if (!ek_wg_take(gpu, &gpu->memory.textures, ek_wg_texture_bytes(&made))) {
    ek_pool_free(&gpu->texture_pool, handle);
    return (ek_gpu_texture_h){0};
  }
  ek_js_gpu_texture_create(slot, desc->width, desc->height, format.data, format.len, target, samples, mips);
  gpu->textures[slot] = made;
  return (ek_gpu_texture_h){ handle };
}

// WebGPU orders queue writes before later submits and after earlier ones, so
// there is nothing to wait for, and the frame being recorded sees the texels.
bool ek_gpu_texture_write(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                          const void *texels) {
  return ek_gpu_texture_write_pro(gpu, texture, 0, x, y, width, height, texels);
}

bool ek_gpu_texture_write_pro(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 level, u32 x, u32 y, u32 width, u32 height,
                              const void *texels) {
  EK_ASSERT(!gpu->cmd.in_pass);
  if (!ek_pool_alive(&gpu->texture_pool, texture.v) || texture.v == gpu->canvas.v) return false;
  const ek_wg_texture_t *t = &gpu->textures[ek_handle_index(texture.v)];
  if (ek_gpu_format_is_depth(t->format) || t->samples > 1 || level >= EK_MAX(t->mips, 1u)) return false;
  u32 lw = EK_MAX(t->width >> level, 1u), lh = EK_MAX(t->height >> level, 1u);
  if (!width || !height || x > lw || y > lh || width > lw - x || height > lh - y) return false;
  ek_js_gpu_texture_write(ek_handle_index(texture.v), level, x, y, width, height, ek_gpu_format_bytes(t->format), texels);
  return true;
}

static void ek_wg_texture_release(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  ek_js_gpu_texture_destroy(ek_handle_index(texture.v));
  gpu->memory.textures -= ek_wg_texture_bytes(&gpu->textures[ek_handle_index(texture.v)]);
  gpu->textures[ek_handle_index(texture.v)] = (ek_wg_texture_t){0};
  ek_pool_free(&gpu->texture_pool, texture.v);
}

// WebGPU keeps a destroyed texture's memory until queued work using it is done;
// mid-frame destroys wait until ek_gpu_frame_end submits cmd->words.
void ek_gpu_texture_destroy(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  if (!texture.v || texture.v == gpu->canvas.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->texture_pool, texture.v));
  if (gpu->in_frame && gpu->dead_texture_count < EK_ARRAY_COUNT(gpu->dead_textures)) {
    gpu->dead_textures[gpu->dead_texture_count++] = texture;
    return;
  }
  ek_wg_texture_release(gpu, texture);
}

bool ek_gpu_texture_replace(ek_gpu_t *gpu, ek_gpu_texture_h dst, ek_gpu_texture_h src) {
  (void)gpu;
  (void)dst;
  (void)src;
  return false;
}

void ek_gpu_texture_size(ek_gpu_t *gpu, ek_gpu_texture_h texture, u32 *width, u32 *height) {
  *width = *height = 0;
  if (!ek_pool_alive(&gpu->texture_pool, texture.v)) return;
  const ek_wg_texture_t *t = &gpu->textures[ek_handle_index(texture.v)];
  *width = t->width;
  *height = t->height;
}

ek_gpu_sampler_h ek_gpu_sampler_create(ek_gpu_t *gpu, const ek_gpu_sampler_desc_t *desc) {
  u32 handle = ek_pool_alloc(&gpu->sampler_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "sampler pool full ({} samplers)", sp_fmt_uint(EK_WG_MAX_SAMPLERS));
    return (ek_gpu_sampler_h){0};
  }
  if (!ek_js_gpu_sampler_create(ek_handle_index(handle), (u32)desc->filter, (u32)desc->wrap, (u32)desc->compare,
                                desc->mipmaps ? 1u : 0u, desc->mipmaps ? EK_MIN(desc->anisotropy, 16u) : 0u)) {
    ek_pool_free(&gpu->sampler_pool, handle);
    return (ek_gpu_sampler_h){0};
  }
  return (ek_gpu_sampler_h){ handle };
}

void ek_gpu_sampler_destroy(ek_gpu_t *gpu, ek_gpu_sampler_h sampler) {
  if (!sampler.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->sampler_pool, sampler.v));
  ek_js_gpu_sampler_destroy(ek_handle_index(sampler.v));
  ek_pool_free(&gpu->sampler_pool, sampler.v);
}

ek_gpu_buffer_h ek_gpu_buffer_create(ek_gpu_t *gpu, u64 size) {
  if (!size || size % 4u || size > UINT32_MAX) {
    EK_LOG(EK_LOG_ERROR, "gpu", "buffer of {} bytes: the size must be a positive multiple of 4, under 4 GB",
           sp_fmt_uint(size));
    return (ek_gpu_buffer_h){0};
  }
  u32 handle = ek_pool_alloc(&gpu->buffer_pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "gpu", "buffer pool full ({} buffers)", sp_fmt_uint(EK_WG_MAX_BUFFERS));
    return (ek_gpu_buffer_h){0};
  }
  if (!ek_wg_take(gpu, &gpu->memory.buffers, size)) {
    ek_pool_free(&gpu->buffer_pool, handle);
    return (ek_gpu_buffer_h){0};
  }
  ek_js_gpu_buffer_create(ek_handle_index(handle), (u32)size);
  gpu->buffer_sizes[ek_handle_index(handle)] = size;
  return (ek_gpu_buffer_h){ handle };
}

// A queue write: ordered before later submits, so nothing waits.
bool ek_gpu_buffer_write(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, const void *data, u64 size) {
  EK_ASSERT(!gpu->cmd.in_pass && ek_pool_alive(&gpu->buffer_pool, buffer.v));
  u64 capacity = gpu->buffer_sizes[ek_handle_index(buffer.v)];
  if (!size || size % 4u || offset % 4u || offset > capacity || size > capacity - offset) return false;
  ek_js_gpu_buffer_write(ek_handle_index(buffer.v), (u32)offset, data, (u32)size);
  return true;
}

bool ek_gpu_buffer_grow(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 size) {
  EK_ASSERT(!gpu->in_frame && ek_pool_alive(&gpu->buffer_pool, buffer.v));
  u64 *has = &gpu->buffer_sizes[ek_handle_index(buffer.v)];
  EK_ASSERT(size % 4u == 0 && size >= *has && size <= UINT32_MAX);
  if (!ek_wg_take(gpu, &gpu->memory.buffers, size)) return false;
  ek_js_gpu_buffer_grow(ek_handle_index(buffer.v), (u32)size);
  gpu->memory.buffers -= *has;
  *has = size;
  return true;
}

static void ek_wg_buffer_release(ek_gpu_t *gpu, ek_gpu_buffer_h buffer) {
  for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) {
    if (gpu->global[g].v == buffer.v) gpu->global[g] = (ek_gpu_buffer_h){0};
    if (gpu->global_sent[g] == ek_handle_index(buffer.v) + 1u) {
      ek_js_gpu_set_global(g, 0);
      gpu->global_sent[g] = 0;
    }
  }
  ek_js_gpu_buffer_destroy(ek_handle_index(buffer.v));
  gpu->memory.buffers -= gpu->buffer_sizes[ek_handle_index(buffer.v)];
  gpu->buffer_sizes[ek_handle_index(buffer.v)] = 0;
  ek_pool_free(&gpu->buffer_pool, buffer.v);
}

void ek_gpu_buffer_destroy(ek_gpu_t *gpu, ek_gpu_buffer_h buffer) {
  if (!buffer.v) return;
  EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
  if (gpu->in_frame && gpu->dead_buffer_count < EK_ARRAY_COUNT(gpu->dead_buffers)) {
    gpu->dead_buffers[gpu->dead_buffer_count++] = buffer;
    return;
  }
  ek_wg_buffer_release(gpu, buffer);
}

void ek_gpu_set_global_buffer(ek_gpu_t *gpu, u32 slot, ek_gpu_buffer_h buffer) {
  EK_ASSERT(slot < EK_GPU_GLOBAL_BUFFERS);
  EK_ASSERT(!buffer.v || ek_pool_alive(&gpu->buffer_pool, buffer.v));
  gpu->global[slot] = buffer;
}

// One staging block for transient memory: the previous frame's was handed to
// the GPU at its ek_gpu_frame_end, so it is free again.
ek_gpu_cmd_t *ek_gpu_frame_begin(ek_gpu_t *gpu) {
  EK_ASSERT(!gpu->in_frame);
  for (u32 g = 0; g < EK_GPU_GLOBAL_BUFFERS; g++) {
    u32 global = gpu->global[g].v ? ek_handle_index(gpu->global[g].v) + 1u : 0u;
    if (global != gpu->global_sent[g]) {
      ek_js_gpu_set_global(g, global);
      gpu->global_sent[g] = global;
    }
  }
  gpu->cmd.count = 0;
  gpu->cmd.zone = 0;
  sp_atomic_u64_store(&gpu->cmd.transient_used, 0, SP_ATOMIC_RELAXED);
  gpu->in_frame = true;
  return &gpu->cmd;
}

// The canvas always has a texture to give; JS fetches it at the first pass.
bool ek_gpu_frame_acquire(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd, u32 width, u32 height) {
  EK_ASSERT(gpu->in_frame && cmd == &gpu->cmd);
  (void)cmd;
  if (width == 0 || height == 0) return false;
  gpu->textures[ek_handle_index(gpu->canvas.v)] = (ek_wg_texture_t){ .width = width, .height = height, .format = gpu->format, .samples = 1, .mips = 1 };
  return true;
}

// The browser presents the canvas when the frame's task ends.
void ek_gpu_frame_end(ek_gpu_t *gpu, ek_gpu_cmd_t *cmd) {
  EK_ASSERT(gpu->in_frame && cmd == &gpu->cmd);
  EK_ASSERT(!cmd->in_pass);
  u64 used = EK_MIN(sp_atomic_u64_load(&cmd->transient_used, SP_ATOMIC_RELAXED), EK_GPU_TRANSIENT_BYTES);
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].state != 1u) continue;
    if (gpu->reads[i].source.v) {
      if (!ek_pool_alive(&gpu->buffer_pool, gpu->reads[i].source.v)) {
        gpu->reads[i].state = 3;
        continue;
      }
      gpu->reads[i].state = 2;
      ek_wg_emit(cmd, EK_WG_OP_READ_BUFFER);
      ek_wg_emit(cmd, i);
      ek_wg_emit(cmd, ek_handle_index(gpu->reads[i].source.v));
      ek_wg_emit(cmd, gpu->reads[i].source_offset);
      ek_wg_emit(cmd, gpu->reads[i].source_size);
      continue;
    }
    ek_gpu_texture_h t = gpu->reads[i].window ? gpu->canvas : gpu->reads[i].texture;
    const ek_wg_texture_t *tex = &gpu->textures[ek_handle_index(t.v)];
    // The canvas only has an image to copy in a frame that drew.
    if (gpu->reads[i].window && (!tex->width || !cmd->count)) continue;
    if (!ek_pool_alive(&gpu->texture_pool, t.v)) {
      gpu->reads[i].state = 3;
      continue;
    }
    gpu->reads[i].width = tex->width;
    gpu->reads[i].height = tex->height;
    gpu->reads[i].state = 2;
    ek_wg_emit(cmd, EK_WG_OP_READ);
    ek_wg_emit(cmd, i);
    ek_wg_emit(cmd, ek_handle_index(t.v));
  }
  ek_js_gpu_submit(cmd->words, cmd->count, cmd->transient, (u32)used);
  ek_wg_count(gpu);
  gpu->in_frame = false;
  for (u32 i = 0; i < gpu->dead_texture_count; i++) ek_wg_texture_release(gpu, gpu->dead_textures[i]);
  gpu->dead_texture_count = 0;
  for (u32 i = 0; i < gpu->dead_buffer_count; i++) ek_wg_buffer_release(gpu, gpu->dead_buffers[i]);
  gpu->dead_buffer_count = 0;
}

void ek_gpu_set_present(ek_gpu_t *gpu, ek_gpu_present_t present) {
  (void)gpu;
  (void)present; // the browser presents at the display's rate
}

// The browser paces frames by the display itself and says nothing of when one is shown.
// No bindless textures on WebGPU: 8 slots a draw.
bool ek_gpu_bindless(ek_gpu_t *gpu) {
  (void)gpu;
  return false;
}

u32 ek_gpu_texture_index(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  (void)texture;
  ek_wg_warn_bindless(gpu, 1u << 1, "ek_gpu_texture_index");
  return 0;
}

u32 ek_gpu_sampler_index(ek_gpu_t *gpu, ek_gpu_sampler_h sampler) {
  (void)sampler;
  ek_wg_warn_bindless(gpu, 1u << 2, "ek_gpu_sampler_index");
  return 0;
}

void ek_gpu_bind_bindless(ek_gpu_cmd_t *cmd) {
  ek_wg_warn_bindless(cmd->gpu, 1u << 3, "ek_gpu_bind_bindless");
}

// The browser has WebGPU or not: nothing to load.
struct ek_gpu_loader {
  u8 unused;
};

ek_gpu_loader_t *ek_gpu_loader_open(ek_arena_t *arena) {
  return EK_PUSH(arena, ek_gpu_loader_t);
}

void ek_gpu_loader_close(ek_gpu_loader_t *loader) {
  (void)loader;
}

u32 ek_gpu_window_kinds(const ek_gpu_loader_t *loader, ek_arena_t *scratch) {
  (void)loader;
  (void)scratch;
  return 1u << EK_NATIVE_WINDOW_WEB;
}

u64 ek_gpu_frame_pace(ek_gpu_t *gpu, u32 queued) {
  (void)queued;
  (void)gpu;
  return 0;
}

u64 ek_gpu_frame_presented(ek_gpu_t *gpu) {
  (void)gpu;
  return 0;
}

f32 ek_gpu_copy_time(ek_gpu_t *gpu) {
  (void)gpu;
  return 0.0f;
}

f32 ek_gpu_frame_time(ek_gpu_t *gpu) {
  (void)gpu;
  return (f32)ek_js_gpu_frame_time();
}

f32 ek_gpu_zone_time(ek_gpu_t *gpu, u32 zone) {
  (void)gpu;
  return zone && zone < EK_GPU_ZONES ? (f32)ek_js_gpu_zone_time(zone) : 0.0f;
}

// The browser doesn't say which kind it gave: the web's common case.
bool ek_gpu_integrated(ek_gpu_t *gpu) {
  (void)gpu;
  return true;
}

// Reading back takes frames here (ek_gpu_texture_read): nothing can wait for it.
bool ek_gpu_screenshot_waits(ek_gpu_t *gpu) {
  (void)gpu;
  return false;
}

void ek_gpu_screenshot_request(ek_gpu_t *gpu) { (void)gpu; }

bool ek_gpu_screenshot_read(ek_gpu_t *gpu, ek_arena_t *arena, ek_gpu_image_t *out) {
  (void)gpu;
  (void)arena;
  *out = (ek_gpu_image_t){0};
  return false;
}

bool ek_gpu_readback_request(ek_gpu_t *gpu, u64 tag) {
  (void)gpu;
  (void)tag;
  return false;
}

bool ek_gpu_readback_acquire(ek_gpu_t *gpu, ek_gpu_readback_t *out, bool wait) {
  (void)gpu;
  (void)wait;
  *out = (ek_gpu_readback_t){0};
  return false;
}

void ek_gpu_readback_release(ek_gpu_t *gpu) { (void)gpu; }
void ek_gpu_readback_discard(ek_gpu_t *gpu) { (void)gpu; }

u32 ek_gpu_texture_read(ek_gpu_t *gpu, ek_gpu_texture_h texture) {
  if (texture.v) {
    if (!ek_pool_alive(&gpu->texture_pool, texture.v) || texture.v == gpu->canvas.v) return 0;
    const ek_wg_texture_t *t = &gpu->textures[ek_handle_index(texture.v)];
    if (t->samples > 1 || (t->format != EK_GPU_FORMAT_RGBA8_SRGB && t->format != EK_GPU_FORMAT_RGBA8_UNORM)) return 0;
  }
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].state) continue;
    gpu->reads[i].state = 1;
    gpu->reads[i].texture = texture;
    gpu->reads[i].source = (ek_gpu_buffer_h){0};
    gpu->reads[i].window = !texture.v;
    gpu->reads[i].generation = gpu->reads[i].generation % 0xFFFFu + 1u;
    return i + 1u + gpu->reads[i].generation * 256u;
  }
  return 0;
}

u32 ek_gpu_buffer_read(ek_gpu_t *gpu, ek_gpu_buffer_h buffer, u64 offset, u64 size) {
  if (!ek_pool_alive(&gpu->buffer_pool, buffer.v)) return 0;
  u64 have = gpu->buffer_sizes[ek_handle_index(buffer.v)];
  if (!size || size % 4u || offset % 4u || offset > have || size > have - offset) return 0;
  for (u32 i = 0; i < EK_GPU_READS; i++) {
    if (gpu->reads[i].state) continue;
    gpu->reads[i].state = 1;
    gpu->reads[i].texture = (ek_gpu_texture_h){0};
    gpu->reads[i].source = buffer;
    gpu->reads[i].source_offset = (u32)offset;
    gpu->reads[i].source_size = (u32)size;
    gpu->reads[i].window = false;
    gpu->reads[i].generation = gpu->reads[i].generation % 0xFFFFu + 1u;
    return i + 1u + gpu->reads[i].generation * 256u;
  }
  return 0;
}

static u32 ek_wg_read_slot(ek_gpu_t *gpu, u32 ticket) {
  u32 i = (ticket & 255u) - 1u;
  return i < EK_GPU_READS && gpu->reads[i].generation == ticket >> 8 && gpu->reads[i].state ? i : EK_GPU_READS;
}

ek_gpu_read_t ek_gpu_read_poll(ek_gpu_t *gpu, u32 ticket, u32 *width, u32 *height) {
  u32 i = ek_wg_read_slot(gpu, ticket);
  if (i == EK_GPU_READS || gpu->reads[i].state == 3u) return EK_GPU_READ_FAILED;
  if (gpu->reads[i].state != 2u) return EK_GPU_READ_PENDING;
  u32 state = ek_js_gpu_read_poll(i, width, height);
  return state == 1u ? EK_GPU_READ_READY : state ? EK_GPU_READ_FAILED : EK_GPU_READ_PENDING;
}

bool ek_gpu_read_take(ek_gpu_t *gpu, u32 ticket, u8 *rgba) {
  u32 w, h, i = ek_wg_read_slot(gpu, ticket);
  if (ek_gpu_read_poll(gpu, ticket, &w, &h) != EK_GPU_READ_READY || !ek_js_gpu_read_take(i, rgba)) return false;
  if (gpu->reads[i].window) {
    bool bgra = gpu->format == EK_GPU_FORMAT_BGRA8_SRGB || gpu->format == EK_GPU_FORMAT_BGRA8_UNORM;
    for (u64 k = 0; k < (u64)w * h * 4u; k += 4u) {
      u8 b = rgba[k];
      if (bgra) rgba[k] = rgba[k + 2u], rgba[k + 2u] = b;
      rgba[k + 3u] = 255u; // what the page shows (a transparent canvas shows the page through: not read back)
    }
  }
  gpu->reads[i].state = 0;
  return true;
}

void ek_gpu_read_free(ek_gpu_t *gpu, u32 ticket) {
  u32 i = ek_wg_read_slot(gpu, ticket);
  if (i == EK_GPU_READS) return;
  if (gpu->reads[i].state == 2u) ek_js_gpu_read_free(i);
  gpu->reads[i].state = 0;
}

ek_gpu_texture_h ek_gpu_swapchain_texture(ek_gpu_t *gpu) {
  return gpu->canvas;
}

ek_gpu_format_t ek_gpu_swapchain_format(ek_gpu_t *gpu) {
  return gpu->format;
}

sp_str_t ek_gpu_shader_extension(ek_gpu_t *gpu) {
  (void)gpu;
  return sp_str_lit(".wgsl");
}

ek_gpu_transient_t ek_gpu_transient_alloc(ek_gpu_cmd_t *cmd, u64 size) {
  // A size past the frame's memory fails before it is rounded (near 2^64 the rounding wraps, and so would the sum).
  u64 aligned = size <= EK_GPU_TRANSIENT_BYTES ? (size + EK_GPU_TRANSIENT_ALIGN - 1) & ~(u64)(EK_GPU_TRANSIENT_ALIGN - 1) : 0;
  u64 offset = aligned ? sp_atomic_u64_add(&cmd->transient_used, aligned, SP_ATOMIC_RELAXED) : 0;
  if (aligned == 0 || offset > EK_GPU_TRANSIENT_BYTES - aligned) {
    EK_LOG(EK_LOG_ERROR, "gpu", "transient memory full: {} bytes asked, {} per frame", sp_fmt_uint(size),
           sp_fmt_uint(EK_GPU_TRANSIENT_BYTES));
    return (ek_gpu_transient_t){0};
  }
  return (ek_gpu_transient_t){ .data = cmd->transient + offset, .offset = offset, .size = size };
}

void ek_gpu_bind(ek_gpu_cmd_t *cmd, ek_gpu_transient_t uniform, ek_gpu_transient_t storage) {
  EK_ASSERT(uniform.size <= EK_GPU_UNIFORM_RANGE && storage.size <= EK_GPU_STORAGE_RANGE);
  ek_wg_emit(cmd, EK_WG_OP_BIND);
  ek_wg_emit(cmd, (u32)uniform.offset);
  ek_wg_emit(cmd, (u32)storage.offset);
}

bool ek_gpu_texture_upload(ek_gpu_cmd_t *cmd, ek_gpu_texture_h texture, u32 x, u32 y, u32 width, u32 height,
                           ek_gpu_transient_t src) {
  ek_gpu_t *gpu = cmd->gpu;
  EK_ASSERT(!cmd->in_pass && gpu->in_frame);
  if (!ek_pool_alive(&gpu->texture_pool, texture.v) || texture.v == gpu->canvas.v) return false;
  const ek_wg_texture_t *t = &gpu->textures[ek_handle_index(texture.v)];
  u32 bytes = ek_gpu_format_bytes(t->format);
  if (ek_gpu_format_is_depth(t->format) || t->samples > 1) return false;
  if (!width || !height || x > t->width || y > t->height || width > t->width - x || height > t->height - y ||
      !src.data || src.size < (u64)width * height * bytes) {
    return false;
  }
  ek_wg_emit(cmd, EK_WG_OP_UPLOAD_TEXTURE);
  ek_wg_emit(cmd, ek_handle_index(texture.v));
  ek_wg_emit(cmd, x);
  ek_wg_emit(cmd, y);
  ek_wg_emit(cmd, width);
  ek_wg_emit(cmd, height);
  ek_wg_emit(cmd, bytes);
  ek_wg_emit(cmd, (u32)src.offset);
  return true;
}

bool ek_gpu_buffer_upload(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_transient_t src) {
  ek_gpu_t *gpu = cmd->gpu;
  EK_ASSERT(!cmd->in_pass && gpu->in_frame);
  EK_ASSERT(ek_pool_alive(&gpu->buffer_pool, buffer.v));
  u64 size = gpu->buffer_sizes[ek_handle_index(buffer.v)];
  if (!src.data || !src.size || src.size % 4u || offset % 4u || offset > size || src.size > size - offset) return false;
  ek_wg_emit(cmd, EK_WG_OP_UPLOAD_BUFFER);
  ek_wg_emit(cmd, ek_handle_index(buffer.v));
  ek_wg_emit(cmd, (u32)offset);
  ek_wg_emit(cmd, (u32)src.offset);
  ek_wg_emit(cmd, (u32)src.size);
  return true;
}

bool ek_gpu_buffer_upload_regions(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, const ek_gpu_buffer_region_t *regions,
                                  u32 count) {
  EK_ASSERT(ek_pool_alive(&cmd->gpu->buffer_pool, buffer.v));
  u64 size = cmd->gpu->buffer_sizes[ek_handle_index(buffer.v)];
  for (u32 i = 0; i < count; i++) {
    u64 bytes = regions[i].src.size, offset = regions[i].offset;
    if (!regions[i].src.data || !bytes || bytes % 4u || offset % 4u || offset > size || bytes > size - offset) return false;
  }
  for (u32 i = 0; i < count; i++) ek_gpu_buffer_upload(cmd, buffer, regions[i].offset, regions[i].src);
  return true;
}

void ek_gpu_pass_begin(ek_gpu_cmd_t *cmd, const ek_gpu_pass_desc_t *desc) {
  EK_ASSERT(!cmd->in_pass);
  EK_ASSERT(desc->color_count <= EK_GPU_MAX_COLOR_TARGETS && (desc->color_count > 0 || desc->depth.texture.v));
  ek_wg_emit(cmd, EK_WG_OP_PASS_BEGIN);
  ek_wg_emit(cmd, desc->color_count);
  for (u32 i = 0; i < desc->color_count; i++) {
    const ek_gpu_color_target_t *target = &desc->colors[i];
    EK_ASSERT(ek_pool_alive(&cmd->gpu->texture_pool, target->texture.v));
    ek_wg_emit(cmd, ek_handle_index(target->texture.v));
    ek_wg_emit(cmd, (u32)target->load);
    ek_wg_emit(cmd, (u32)target->store);
    ek_wg_emit_f32(cmd, target->clear.r);
    ek_wg_emit_f32(cmd, target->clear.g);
    ek_wg_emit_f32(cmd, target->clear.b);
    ek_wg_emit_f32(cmd, target->clear.a);
    EK_ASSERT(!target->resolve.v || ek_pool_alive(&cmd->gpu->texture_pool, target->resolve.v));
    ek_wg_emit(cmd, target->resolve.v ? ek_handle_index(target->resolve.v) + 1u : 0u);
  }
  EK_ASSERT(!desc->depth.texture.v || ek_pool_alive(&cmd->gpu->texture_pool, desc->depth.texture.v));
  ek_wg_emit(cmd, desc->depth.texture.v ? ek_handle_index(desc->depth.texture.v) + 1u : 0u);
  ek_wg_emit(cmd, (u32)desc->depth.load);
  ek_wg_emit(cmd, (u32)desc->depth.store);
  ek_wg_emit_f32(cmd, desc->depth.clear);
  cmd->in_pass = true;
}

void ek_gpu_pass_end(ek_gpu_cmd_t *cmd) {
  EK_ASSERT(cmd->in_pass);
  ek_wg_emit(cmd, EK_WG_OP_PASS_END);
  cmd->in_pass = false;
}

void ek_gpu_set_pipeline(ek_gpu_cmd_t *cmd, ek_gpu_pipeline_h pipeline) {
  EK_ASSERT(ek_pool_alive(&cmd->gpu->pipeline_pool, pipeline.v));
  EK_ASSERT(cmd->gpu->pipeline_compute[ek_handle_index(pipeline.v)] == !cmd->in_pass &&
            "render pipelines inside passes, compute pipelines outside");
  ek_wg_emit(cmd, EK_WG_OP_SET_PIPELINE);
  ek_wg_emit(cmd, ek_handle_index(pipeline.v));
}

void ek_gpu_bind_buffers(ek_gpu_cmd_t *cmd, const ek_gpu_buffer_h buffers[EK_GPU_BOUND_BUFFERS]) {
  ek_wg_emit(cmd, EK_WG_OP_BIND_BUFFERS);
  for (u32 i = 0; i < EK_GPU_BOUND_BUFFERS; i++) {
    EK_ASSERT(!buffers[i].v || ek_pool_alive(&cmd->gpu->buffer_pool, buffers[i].v));
    ek_wg_emit(cmd, buffers[i].v ? ek_handle_index(buffers[i].v) + 1u : 0u);
  }
}

void ek_gpu_dispatch(ek_gpu_cmd_t *cmd, u32 x, u32 y, u32 z) {
  EK_ASSERT(!cmd->in_pass && cmd->gpu->in_frame);
  if (!x || !y || !z) return;
  ek_wg_emit(cmd, EK_WG_OP_DISPATCH);
  ek_wg_emit(cmd, x);
  ek_wg_emit(cmd, y);
  ek_wg_emit(cmd, z);
  ek_wg_emit(cmd, cmd->zone);
}

void ek_gpu_dispatch_indirect(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset) {
  EK_ASSERT(!cmd->in_pass && cmd->gpu->in_frame);
  EK_ASSERT(ek_pool_alive(&cmd->gpu->buffer_pool, buffer.v) && !(offset & 3u));
  ek_wg_emit(cmd, EK_WG_OP_DISPATCH);
  ek_wg_emit(cmd, 0); // no x: y is the buffer, z the offset
  ek_wg_emit(cmd, ek_handle_index(buffer.v));
  ek_wg_emit(cmd, (u32)offset);
  ek_wg_emit(cmd, cmd->zone);
}

void ek_gpu_zone(ek_gpu_cmd_t *cmd, u32 zone) {
  EK_ASSERT(zone < EK_GPU_ZONES);
  cmd->zone = zone < EK_GPU_ZONES ? zone : 0u;
}

void ek_gpu_bind_textures(ek_gpu_cmd_t *cmd, const ek_gpu_texture_h textures[EK_GPU_TEXTURE_SLOTS],
                          const ek_gpu_sampler_h samplers[EK_GPU_TEXTURE_SLOTS]) {
  ek_gpu_texture_bindings_t b = {0};
  EK_MEM_COPY(b.textures, textures, sizeof(b.textures));
  EK_MEM_COPY(b.samplers, samplers, sizeof(b.samplers));
  ek_gpu_bind_textures_pro(cmd, &b);
}

void ek_gpu_bind_textures_pro(ek_gpu_cmd_t *cmd, const ek_gpu_texture_bindings_t *bindings) {
  EK_ASSERT(cmd->in_pass);
  ek_gpu_t *gpu = cmd->gpu;
  ek_wg_emit(cmd, EK_WG_OP_BIND_TEXTURES);
  for (u32 i = 0; i < EK_GPU_TEXTURE_SLOTS; i++) {
    ek_gpu_texture_h t = bindings->textures[i];
    EK_ASSERT(ek_pool_alive(&gpu->texture_pool, t.v) && t.v != gpu->canvas.v);
    EK_ASSERT(!ek_gpu_format_is_depth(gpu->textures[ek_handle_index(t.v)].format) &&
              gpu->textures[ek_handle_index(t.v)].samples <= 1);
    ek_wg_emit(cmd, ek_handle_index(t.v));
  }
  for (u32 i = 0; i < EK_GPU_TEXTURE_SLOTS; i++) {
    EK_ASSERT(ek_pool_alive(&gpu->sampler_pool, bindings->samplers[i].v));
    ek_wg_emit(cmd, ek_handle_index(bindings->samplers[i].v));
  }
  ek_gpu_texture_h depth = bindings->depth;
  EK_ASSERT(!depth.v || (ek_pool_alive(&gpu->texture_pool, depth.v) &&
                         ek_gpu_format_is_depth(gpu->textures[ek_handle_index(depth.v)].format) &&
                         gpu->textures[ek_handle_index(depth.v)].samples <= 1));
  EK_ASSERT(!bindings->depth_sampler.v || ek_pool_alive(&gpu->sampler_pool, bindings->depth_sampler.v));
  ek_wg_emit(cmd, depth.v ? ek_handle_index(depth.v) + 1u : 0u);
  ek_wg_emit(cmd, bindings->depth_sampler.v ? ek_handle_index(bindings->depth_sampler.v) + 1u : 0u);
  for (u32 i = 0; i < EK_GPU_RAW_SLOTS; i++) {
    ek_gpu_texture_h raw = bindings->raw[i];
    EK_ASSERT(!raw.v || (ek_pool_alive(&gpu->texture_pool, raw.v) && gpu->textures[ek_handle_index(raw.v)].samples <= 1));
    ek_wg_emit(cmd, raw.v ? ek_handle_index(raw.v) + 1u : 0u);
  }
}

// JS clamps it to the pass's targets: WebGPU rejects a viewport outside them.
void ek_gpu_set_viewport(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height) {
  EK_ASSERT(cmd->in_pass);
  ek_wg_emit(cmd, EK_WG_OP_VIEWPORT);
  ek_wg_emit(cmd, (u32)x);
  ek_wg_emit(cmd, (u32)y);
  ek_wg_emit(cmd, width);
  ek_wg_emit(cmd, height);
}

// JS clamps the rectangle to the pass's targets: WebGPU rejects one outside them.
void ek_gpu_set_scissor(ek_gpu_cmd_t *cmd, s32 x, s32 y, u32 width, u32 height) {
  EK_ASSERT(cmd->in_pass);
  ek_wg_emit(cmd, EK_WG_OP_SCISSOR);
  ek_wg_emit(cmd, (u32)x);
  ek_wg_emit(cmd, (u32)y);
  ek_wg_emit(cmd, width);
  ek_wg_emit(cmd, height);
}

void ek_gpu_draw(ek_gpu_cmd_t *cmd, u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance) {
  EK_ASSERT(cmd->in_pass);
  EK_ASSERT(first_instance == 0);
  ek_wg_emit(cmd, EK_WG_OP_DRAW);
  ek_wg_emit(cmd, vertex_count);
  ek_wg_emit(cmd, instance_count);
  ek_wg_emit(cmd, first_vertex);
  ek_wg_emit(cmd, first_instance);
}

void ek_gpu_set_index_buffer(ek_gpu_cmd_t *cmd, ek_gpu_buffer_h buffer, u64 offset, ek_gpu_index_t type) {
  EK_ASSERT(cmd->in_pass && offset % 4u == 0);
  EK_ASSERT(!buffer.v || ek_pool_alive(&cmd->gpu->buffer_pool, buffer.v));
  ek_wg_emit(cmd, EK_WG_OP_SET_INDEX);
  ek_wg_emit(cmd, buffer.v ? ek_handle_index(buffer.v) + 1u : 0u);
  ek_wg_emit(cmd, (u32)offset);
  ek_wg_emit(cmd, (u32)type);
}

void ek_gpu_draw_indexed(ek_gpu_cmd_t *cmd, u32 index_count, u32 instance_count, u32 first_index, s32 base_vertex) {
  EK_ASSERT(cmd->in_pass);
  EK_ASSERT(base_vertex == 0);
  ek_wg_emit(cmd, EK_WG_OP_DRAW_INDEXED);
  ek_wg_emit(cmd, index_count);
  ek_wg_emit(cmd, instance_count);
  ek_wg_emit(cmd, first_index);
  ek_wg_emit(cmd, (u32)base_vertex);
}

bool ek_gpu_video_encode_supported(ek_gpu_t *gpu) { (void)gpu; return false; }

ek_gpu_video_enc_t *ek_gpu_video_enc_create(ek_gpu_t *gpu, ek_arena_t *arena, const ek_gpu_video_enc_desc_t *desc) {
  (void)gpu; (void)arena; (void)desc;
  return NULL;
}

bool ek_gpu_video_enc_encode(ek_gpu_video_enc_t *enc, const u8 *y, const u8 *u, const u8 *v,
                             sp_mem_slice_t *out, bool *keyframe) {
  (void)enc; (void)y; (void)u; (void)v; (void)out; (void)keyframe;
  return false;
}

void ek_gpu_video_enc_destroy(ek_gpu_video_enc_t *enc) { (void)enc; }
