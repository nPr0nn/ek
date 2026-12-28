// WGSL from Shokado's IR, for WebGPU: the code generator Shokado doesn't have (yet), so the web build can use
// .bento shaders too. Part of ek_shaderc (included after Shokado's sources, so it uses Shokado's internals: the IR,
// types, streams, generator helpers); modelled on Shokado's own GLSL generator (skd_gen_glsl.c, MIT), which walks the
// same structured IR.
//
// One WGSL module holds every entry point of the input (WGSL allows several), so the web loads one file as it does
// Slang's WGSL. The module is lowered as for SPIR-V (Vulkan's vertex and instance index count the bases, as WGSL's
// do), then written:
//
// - Values are `let rN: T = ...;` (`var` where they are assigned again: phis, inserts, allocas, arrays and matrices,
//   which dynamic indexes need as references in some compilers). Control flow is Shokado's structured form: `if`,
//   `loop` with `break`/`continue`, phis assigned on the edges, as the GLSL generator does.
// - Bound resources are module variables named by group and binding (`ek_buffer_0_1`), group the binding kind's set
//   and binding its slot as the SPIR-V generator numbers them for Vulkan: entry points that bind the same slot share
//   the variable. Textures sampled with a comparison are depth textures, their samplers comparison samplers.
// - Builtin inputs (vertex index, fragment position...) are entry parameters copied into private variables
//   (`ek_ctx_vertex_id`), since any function may read them. The entry itself reads the parameters: WGSL takes a private
//   variable as different in each thread whatever was stored in it, so a branch on the workgroup's number made every
//   barrier after it an error (Chromium).
// - Structs laid out for buffers (Std140, Std430) get @size where Shokado's offsets need it; layouts WGSL can't
//   express (std140 arrays of scalars, 2-row matrices) stop with an error, as do bindless handles (the web uses the
//   8-slot variant: Ek.Bindless false), atomics, subgroups, 64-bit and 16-bit types.
// - Derivatives in non-uniform control flow are allowed (`diagnostic(off, derivative_uniformity)`): SPIR-V and Slang
//   allow them too.

typedef struct {
  u32 kind;  // EK_WGSL_BASE_*
  u32 base;  // the global, or the value of a local
  u64 first; // into ek_wgsl_t.indexes
  u64 count;
} ek_wgsl_chain_t;

enum { EK_WGSL_BASE_LOCAL, EK_WGSL_BASE_GLOBAL, EK_WGSL_BASE_HANDLE };

typedef struct {
  u32 literal; // a field number or literal index; else a value
  u32 value;
} ek_wgsl_index_t;

typedef struct {
  const SKDIRFunction *function;
  const SKDIRInst *loop; // innermost LOOP
  SKDIRInsts exits;      // phis after that loop
  SKDIRInsts joins;      // phis after the innermost if
  SKDLength arm;         // the arm of that if being written
  u32 depth;
  bool entry;
} ek_wgsl_frame_t;

#define EK_WGSL_MAX_CONTEXTS 32u

// What a bound global became: one per group and binding, and per type of a buffer: entry points may read the same slot
// as different things.
typedef struct {
  u64 key; // group << 32 | binding
  u32 global;
  bool compared; // a texture sampled with a comparison (a depth texture), or such a sampler
  bool written;  // a storage buffer stored to
  bool sampled;  // a texture sampled (not only loaded)
  u32 others;    // of its group and binding before it
} ek_wgsl_bound_t;

typedef struct {
  SKDGenerator base;
  SKDArena *text;                // names, from a scratch arena of the context
  SKDVec(ek_wgsl_index_t) indexes;
  SKDVec(SKDString) fn_names;    // per function once called
  SKDVec(SKDUint32) worklist;    // functions to write
  SKDVec(SKDString) type_names;  // per struct type named, parallel to types_named
  SKDVec(const SKDType *) types_named;
  SKDVec(ek_wgsl_bound_t) bound;
  SKDVec(SKDUint8) samples;      // per global, from skd_gen_walk
  SKDVec(SKDUint8) used;         // per global, reached from an entry point
  SKDIRBindCounts counts;
  const SKDType *contexts[EK_WGSL_MAX_CONTEXTS]; // the type of each context read anywhere (0: unread)
  u32 entry_contexts;                            // the contexts the entry being walked reads (bits)
  bool nonfinite;                                // ek_f32_bits is needed
  bool mule;                                     // ek_umule and ek_imule are needed
  bool compute;                                  // the module has a compute entry point
  bool in_entry;                                 // writing an entry point's own body (its builtins are parameters)
  SKDBufferStream buffers[3];
  SKDStream *types;   // struct declarations
  SKDStream *globals; // module variables
  SKDStream *bodies;  // functions and entry points
} ek_wgsl_t;

#define ek_wgsl_fail(w, ...) skd_fail((w)->base.ctx, SKD_STATUS_GEN, __VA_ARGS__)
#define ek_wgsl_type_of(w, value) skd_gen_type_of(&(w)->base, (value))
#define ek_wgsl_operand_type(w, inst, index) skd_gen_operand_type(&(w)->base, (inst), (index))
#define ek_wgsl_line(stream, frame, ...) (skd_stream_print_repeat((stream), '\t', (frame)->depth), skd_fmt((stream), __VA_ARGS__))

static void ek_wgsl_block(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRBlock *block);

static SKDString ek_wgsl_str(const char *text) {
  SKDLength n = 0;
  while (text[n]) n++;
  union { const char *c; SKDUint8 *u; } bytes = { text }; // skd_string_make takes no const
  return skd_string_make(bytes.u, n);
}
static void ek_wgsl_name_type(ek_wgsl_t *w, const SKDType *type);

// WGSL's keywords and reserved words: a struct field by one of these names is renamed.
static const SKDString EK_WGSL_RESERVED = SKD_STRING_INIT(
  " alias break case const const_assert continue continuing default diagnostic discard else enable false fn for if "
  "let loop override requires return struct switch true var while NULL Self abstract active alignas alignof as asm "
  "asm_fragment async attribute auto await become cast catch class co_await co_return co_yield coherent "
  "column_major common compile compile_fragment concept const_cast consteval constexpr constinit crate debugger "
  "decltype delete demote demote_to_helper do dynamic_cast enum explicit export extends extern external fallthrough "
  "filter final finally friend from fxgroup get goto groupshared highp impl implements import inline instanceof "
  "interface layout lowp macro macro_rules match mediump meta mod module move mut mutable namespace new nil noexcept "
  "noinline nointerpolation non_coherent noncoherent noperspective null nullptr of operator package packoffset "
  "partition pass patch pixelfragment precise precision premerge priv protected pub public readonly ref regardless "
  "register reinterpret_cast require resource restrict self set shared sizeof smooth snorm static static_assert "
  "static_cast std subroutine super target template this thread_local throw trait try type typedef typeid typename "
  "typeof union unless unorm unsafe unsized use using varying virtual volatile wgsl where with writeonly yield "
  "array atomic bool f16 f32 i32 u32 sampler sampler_comparison mat2x2 mat2x3 mat2x4 mat3x2 mat3x3 mat3x4 mat4x2 "
  "mat4x3 mat4x4 vec2 vec3 vec4 ptr ");

static bool ek_wgsl_reserved(SKDString name) {
  SKDLength n = skd_string_length(name), total = skd_string_length(EK_WGSL_RESERVED);
  for (SKDLength at = 0; at + n + 1 < total; at++) {
    if (skd_slice_load(EK_WGSL_RESERVED, at) != ' ' || skd_slice_load(EK_WGSL_RESERVED, at + n + 1) != ' ') continue;
    if (skd_string_equal(skd_string_slice(EK_WGSL_RESERVED, at + 1, n), name)) return true;
  }
  return false;
}

// Letters, digits and single underscores: `a::b` and `a.b` become a_b, runs of underscores one.
static void ek_wgsl_identifier(SKDStream *stream, SKDString name) {
  u8 last = '_';
  for (SKDLength n = skd_string_length(name), i = 0; i < n && i < 200; i++) {
    u8 c = skd_slice_load(name, i);
    bool word = skd_char_is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    c = word ? c : '_';
    if (c == '_' && last == '_') continue;
    skd_stream_print_char(stream, c);
    last = c;
  }
}

static void ek_wgsl_field(SKDStream *stream, const SKDType *type, SKDLength index) {
  SKDString name = type->as.structure.names[index];
  bool plain = skd_string_length(name) != 0 && !ek_wgsl_reserved(name) && skd_slice_load(name, 0) != '_';
  for (SKDLength n = skd_string_length(name), i = 0; plain && i < n; i++) {
    u8 c = skd_slice_load(name, i);
    plain = skd_char_is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c == '_' && i + 1 < n &&
            skd_slice_load(name, i + 1) != '_');
  }
  if (plain) skd_stream_print(stream, name);
  else skd_fmt(stream, "f{}", (SKDUint64)index);
}

// Types.

static void ek_wgsl_scalar(ek_wgsl_t *w, SKDStream *stream, SKDScalarType scalar) {
  if (scalar.kind == SKD_SCALAR_KIND_BOOL) skd_stream_print(stream, SKD_STRING("bool"));
  else if (scalar.bits != 32) ek_wgsl_fail(w, "WGSL here has 32-bit numbers only, not {}-bit", (SKDUint64)scalar.bits);
  else if (scalar.kind == SKD_SCALAR_KIND_FLOAT) skd_stream_print(stream, SKD_STRING("f32"));
  else if (scalar.kind == SKD_SCALAR_KIND_SINT) skd_stream_print(stream, SKD_STRING("i32"));
  else skd_stream_print(stream, SKD_STRING("u32"));
}

static SKDString ek_wgsl_struct_name(const ek_wgsl_t *w, const SKDType *type) {
  for (SKDLength n = skd_vec_length(w->types_named), i = 0; i < n; i++) {
    if (w->types_named[i] == type) return w->type_names[i];
  }
  return SKD_STRING("ek_unnamed");
}

static void ek_wgsl_type(ek_wgsl_t *w, SKDStream *stream, const SKDType *type) {
  switch (type->kind) {
  case SKD_TYPE_KIND_SCALAR: ek_wgsl_scalar(w, stream, type->as.scalar); break;
  case SKD_TYPE_KIND_VECTOR:
    skd_fmt(stream, "vec{}<", (SKDUint64)skd_type_lanes(type));
    ek_wgsl_scalar(w, stream, skd_type_scalar_of(type));
    skd_stream_print_char(stream, '>');
    break;
  case SKD_TYPE_KIND_MATRIX:
    skd_fmt(stream, "mat{}x{}<", (SKDUint64)skd_type_cols(type), (SKDUint64)skd_type_rows(type));
    ek_wgsl_scalar(w, stream, skd_type_scalar_of(type));
    skd_stream_print_char(stream, '>');
    break;
  case SKD_TYPE_KIND_ENUM: skd_stream_print(stream, SKD_STRING("i32")); break;
  case SKD_TYPE_KIND_DOMAIN: ek_wgsl_type(w, stream, skd_type_underlying(type)); break;
  case SKD_TYPE_KIND_STRUCT: skd_stream_print(stream, ek_wgsl_struct_name(w, type)); break;
  case SKD_TYPE_KIND_REFERENCE: ek_wgsl_type(w, stream, skd_type_nonref(type)); break;
  case SKD_TYPE_KIND_ARRAY:
    skd_stream_print(stream, SKD_STRING("array<"));
    ek_wgsl_type(w, stream, skd_type_elem(type));
    if (!skd_type_unsized(type)) skd_fmt(stream, ", {}", (SKDUint64)skd_type_length(type));
    skd_stream_print_char(stream, '>');
    break;
  default:
    if (skd_type_is_handle(type)) ek_wgsl_fail(w, "'{}' is a bindless handle: WebGPU has none (the web uses Ek.Bindless=false)", type);
    else ek_wgsl_fail(w, "WGSL has no '{}' value", type);
  }
}

// WGSL's own layout of a type in a buffer (align, size), for checking Shokado's.
static void ek_wgsl_layout(ek_wgsl_t *w, const SKDType *type, u64 *align, u64 *size) {
  if (type->kind == SKD_TYPE_KIND_DOMAIN || type->kind == SKD_TYPE_KIND_ENUM) {
    *align = *size = 4;
  } else if (type->kind == SKD_TYPE_KIND_SCALAR) {
    if (type->as.scalar.kind == SKD_SCALAR_KIND_BOOL) ek_wgsl_fail(w, "WGSL keeps no bool in a buffer: use u32");
    *align = *size = 4;
  } else if (type->kind == SKD_TYPE_KIND_VECTOR) {
    u64 lanes = skd_type_lanes(type);
    *align = lanes == 2 ? 8 : 16;
    *size = lanes * 4;
  } else if (type->kind == SKD_TYPE_KIND_MATRIX) {
    u64 rows = skd_type_rows(type);
    *align = rows == 2 ? 8 : 16;
    *size = skd_type_cols(type) * *align;
  } else if (type->kind == SKD_TYPE_KIND_ARRAY) {
    u64 a = 0, s = 0;
    ek_wgsl_layout(w, skd_type_elem(type), &a, &s);
    *align = a;
    *size = SKD_ALIGN(s, a) * (skd_type_unsized(type) ? 1 : skd_type_length(type));
  } else if (type->kind == SKD_TYPE_KIND_STRUCT) {
    u64 end = 0, most = 1;
    for (SKDLength n = skd_type_length(type), i = 0; i < n; i++) {
      u64 a = 0, s = 0;
      ek_wgsl_layout(w, skd_slice_load(type->parts, i), &a, &s);
      most = a > most ? a : most;
      end = SKD_ALIGN(end, a) + s;
    }
    // Laid-out structs have their sizes as Shokado's (ek_wgsl_name_type adds @size).
    *align = most;
    *size = skd_type_layout(type) != SKD_LAYOUT_NONE ? type->size : SKD_ALIGN(end, most);
  } else {
    *align = *size = 4;
  }
}

// Arrays in buffers: WGSL's stride is the element's size rounded up to its alignment; Shokado's must match.
static void ek_wgsl_check_strides(ek_wgsl_t *w, const SKDType *type) {
  if (type->kind == SKD_TYPE_KIND_ARRAY) {
    const SKDType *elem = skd_type_elem(type);
    u64 a = 0, s = 0;
    ek_wgsl_layout(w, elem, &a, &s);
    if (SKD_ALIGN(s, a) != skd_layout_stride(type)) {
      ek_wgsl_fail(w, "'{}' has {}-byte elements in its buffer layout, WGSL's are {}: use 4-lane vectors", type,
                   skd_layout_stride(type), SKD_ALIGN(s, a));
    }
    ek_wgsl_check_strides(w, elem);
  } else if (type->kind == SKD_TYPE_KIND_MATRIX && skd_type_rows(type) == 2 && type->align == 16) {
    ek_wgsl_fail(w, "'{}' has 16-byte columns in its buffer layout, WGSL's are 8: use a 4-row matrix", type);
  }
}

// A struct, declared once, with @size where Shokado's offsets need it.
static void ek_wgsl_name_type(ek_wgsl_t *w, const SKDType *type) {
  if (type->kind == SKD_TYPE_KIND_SAMPLER || skd_type_is_handle(type)) return;
  for (SKDLength n = skd_vec_length(w->types_named), i = 0; i < n; i++) if (w->types_named[i] == type) return;
  SKDTypes parts = skd_type_params(type);
  for skd_slice_each(const SKDType *const, elem, parts) ek_wgsl_name_type(w, *elem);
  if (type->kind != SKD_TYPE_KIND_STRUCT) return;
  for (SKDLength n = skd_vec_length(w->types_named), i = 0; i < n; i++) if (w->types_named[i] == type) return;
  SKDContext *ctx = w->base.ctx;
  SKDBufferStream buffer;
  SKDStream *named = skd_acquire_scratch_stream(ctx, &buffer);
  skd_fmt(named, "S{}_", (SKDUint64)skd_vec_length(w->types_named));
  ek_wgsl_identifier(named, type->as.structure.name);
  SKDString text, name;
  skd_buffer_stream_result(&buffer, &text);
  skd_slice_clone(ctx, &name, &w->text->allocator, text);
  skd_release_scratch_stream(ctx, &buffer);
  skd_vec_push(ctx, w->types_named, type);
  skd_vec_push(ctx, w->type_names, name);

  bool laid = skd_type_layout(type) != SKD_LAYOUT_NONE;
  SKDStream *out = w->types;
  skd_fmt(out, "struct {} {{\n", name);
  SKDLength n = skd_type_length(type);
  for (SKDLength i = 0; i < n; i++) {
    const SKDType *member = skd_slice_load(type->parts, i);
    skd_stream_print_char(out, '\t');
    if (laid) {
      u64 a = 0, s = 0;
      ek_wgsl_layout(w, member, &a, &s);
      u64 offset = skd_layout_offset(type, i);
      u64 next = i + 1 < n ? skd_layout_offset(type, i + 1) : type->size;
      ek_wgsl_check_strides(w, member);
      if (offset % a != 0) {
        ek_wgsl_fail(w, "'{}' is at byte {} of '{}', which WGSL aligns to {}", type->as.structure.names[i], offset,
                     type, a);
      }
      if (i + 1 == n && type->size % type->align != 0) ek_wgsl_fail(w, "'{}' has a size WGSL can't give it", type);
      if (next - offset != s && !(i + 1 == n && skd_type_unsized(member))) skd_fmt(out, "@size({}) ", next - offset);
    }
    ek_wgsl_field(out, type, i);
    skd_stream_print(out, SKD_STRING(": "));
    ek_wgsl_type(w, out, member);
    skd_stream_print(out, SKD_STRING(",\n"));
  }
  skd_stream_print(out, SKD_STRING("}\n\n"));
}

// Values.

static void ek_wgsl_literal(ek_wgsl_t *w, SKDStream *stream, const SKDType *type, SKDUint64 imm) {
  if (type->kind == SKD_TYPE_KIND_ENUM) {
    skd_fmt(stream, "{}i", (SKDSint64)imm);
    return;
  }
  SKDScalarType scalar = skd_type_scalar_of(type);
  if (scalar.bits != 32 && scalar.kind != SKD_SCALAR_KIND_BOOL) {
    ek_wgsl_fail(w, "WGSL here has 32-bit numbers only, not {}-bit", (SKDUint64)scalar.bits);
  }
  if (scalar.kind == SKD_SCALAR_KIND_BOOL) {
    skd_stream_print(stream, imm ? SKD_STRING("true") : SKD_STRING("false"));
  } else if (scalar.kind == SKD_SCALAR_KIND_FLOAT) {
    u32 bits = (u32)imm;
    // No literal for infinities and NaNs, and constant expressions may not make them: a function call is not one.
    if ((bits & 0x7f800000u) == 0x7f800000u) {
      w->nonfinite = true;
      skd_fmt(stream, "ek_f32_bits({}u)", (SKDUint64)bits);
      return;
    }
    // The shortest decimal that reads back as the same float (WGSL reads `1e-05f` and `1.0f` alike); negatives in
    // parentheses, so `a - -1.0f` never meets `--`.
    SKDFloat32 value = skd_f32_from_bits(bits);
    bool negative = (bits >> 31) != 0;
    if (negative) skd_fmt(stream, "({}f)", value);
    else skd_fmt(stream, "{}f", value);
  } else if (scalar.kind == SKD_SCALAR_KIND_UINT) {
    skd_fmt(stream, "{}u", (SKDUint64)(u32)imm);
  } else {
    SKDSint64 v = (SKDSint64)(SKDSint32)(u32)imm;
    if (v == -2147483647 - 1) skd_stream_print(stream, SKD_STRING("(-2147483647i - 1i)"));
    else if (v < 0) skd_fmt(stream, "({}i)", v);
    else skd_fmt(stream, "{}i", v);
  }
}

static void ek_wgsl_value(ek_wgsl_t *w, SKDStream *stream, const SKDType *type, SKDIROperand operand) {
  if (operand.literal) ek_wgsl_literal(w, stream, type, skd_ir_literal_imm(type, operand));
  else skd_fmt(stream, "r{}", (SKDUint64)operand.word);
}

static void ek_wgsl_trace(ek_wgsl_t *w, SKDIRValue value, ek_wgsl_chain_t *chain) {
  const SKDIRInst *source = skd_slice_addr(w->base.function->values, value)->def;
  SKDIROpcode opcode = source ? skd_ir_opcode(source) : SKD_IR_NOP;
  u64 first = skd_vec_length(w->indexes);
  if (opcode == SKD_IR_GLOBAL) {
    *chain = (ek_wgsl_chain_t){ EK_WGSL_BASE_GLOBAL, skd_ir_index(source, 0), first, 0 };
    return;
  }
  bool handle = skd_type_is_handle(ek_wgsl_type_of(w, value));
  if (source && !handle && opcode != SKD_IR_ALLOCA) { // ACCESS: the base, then one more index
    ek_wgsl_trace(w, skd_ir_index(source, 0), chain);
    SKDLength last = skd_slice_length(skd_ir_operands(source)) - 1;
    ek_wgsl_index_t index = { skd_ir_is_literal_at(source, last), skd_ir_index(source, last) };
    chain->count++;
    skd_vec_push(w->base.ctx, w->indexes, index);
    return;
  }
  *chain = (ek_wgsl_chain_t){ handle ? EK_WGSL_BASE_HANDLE : EK_WGSL_BASE_LOCAL, value, first, 0 };
  if (handle) ek_wgsl_fail(w, "a handle that isn't bound: WebGPU has no bindless (the web uses Ek.Bindless=false)");
}

static void ek_wgsl_bound_name(ek_wgsl_t *w, SKDStream *stream, u32 global_id);

static const SKDType *ek_wgsl_base(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_chain_t *chain) {
  if (chain->kind == EK_WGSL_BASE_LOCAL) {
    const SKDIRInst *def = skd_ir_value_def(w->base.function, chain->base);
    if (def) skd_fmt(stream, "r{}", (SKDUint64)chain->base); // an alloca: a function variable
    else skd_fmt(stream, "(*r{})", (SKDUint64)chain->base); // a parameter: a pointer
    return skd_type_nonref(ek_wgsl_type_of(w, chain->base));
  }
  const SKDIRGlobal *global = skd_slice_load(w->base.module->globals, chain->base);
  if (global->storage == SKD_IR_STORAGE_BOUND) ek_wgsl_bound_name(w, stream, chain->base);
  else skd_fmt(stream, "ek_g{}", (SKDUint64)chain->base);
  return global->symbol.type;
}

static void ek_wgsl_member(ek_wgsl_t *w, SKDStream *stream, const SKDType *type, ek_wgsl_index_t index) {
  static const char lanes[] = "xyzw";
  if (type->kind == SKD_TYPE_KIND_STRUCT) {
    skd_stream_print_char(stream, '.');
    ek_wgsl_field(stream, type, index.value);
  } else if (type->kind == SKD_TYPE_KIND_VECTOR && index.literal && index.value < 4) {
    skd_stream_print_char(stream, '.');
    skd_stream_print_char(stream, (SKDUint8)lanes[index.value]);
  } else if (index.literal) {
    skd_fmt(stream, "[{}u]", (SKDUint64)index.value);
  } else {
    skd_fmt(stream, "[r{}]", (SKDUint64)index.value);
  }
  (void)w;
}

// A reference as WGSL's reference expression (a variable and its members).
static void ek_wgsl_reference(ek_wgsl_t *w, SKDStream *stream, SKDIRValue value) {
  u64 mark = skd_vec_length(w->indexes);
  ek_wgsl_chain_t chain;
  ek_wgsl_trace(w, value, &chain);
  const SKDType *type = ek_wgsl_base(w, stream, &chain);
  for (u64 i = 0; i < chain.count; i++) {
    ek_wgsl_index_t index = w->indexes[chain.first + i];
    ek_wgsl_member(w, stream, type, index);
    type = skd_type_member(type, index.value);
  }
  skd_vec_resize(w->base.ctx, w->indexes, mark);
}

static u32 ek_wgsl_base_global(ek_wgsl_t *w, SKDIRValue value, u32 *kind) {
  u64 mark = skd_vec_length(w->indexes);
  ek_wgsl_chain_t chain;
  ek_wgsl_trace(w, value, &chain);
  skd_vec_resize(w->base.ctx, w->indexes, mark);
  *kind = chain.kind;
  return chain.base;
}

static void ek_wgsl_operand(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, SKDLength index) {
  ek_wgsl_value(w, stream, ek_wgsl_operand_type(w, inst, index), skd_ir_operand(inst, index));
}

// An operand WGSL needs as a constant expression (texture offsets, the gather component): literals and constructs
// of them, written out where they are used.
static void ek_wgsl_constant_operand(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, SKDLength index) {
  if (skd_ir_is_literal_at(inst, index)) {
    ek_wgsl_operand(w, stream, inst, index);
    return;
  }
  const SKDIRInst *def = skd_ir_operand_def(w->base.function, inst, index);
  if (!def || skd_ir_opcode(def) != SKD_IR_CONSTRUCT) {
    ek_wgsl_fail(w, "WGSL needs a constant here (a texture offset or gather component)");
    return;
  }
  ek_wgsl_type(w, stream, ek_wgsl_type_of(w, skd_ir_result(def)));
  skd_stream_print_char(stream, '(');
  for (SKDLength n = skd_slice_length(skd_ir_operands(def)), i = 0; i < n; i++) {
    if (i) skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_constant_operand(w, stream, def, i);
  }
  skd_stream_print_char(stream, ')');
}

static void ek_wgsl_declare(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, SKDIRValue value,
                            bool mutable, bool init) {
  skd_stream_print_repeat(stream, '\t', frame->depth);
  skd_fmt(stream, "{} r{}: ", mutable ? SKD_STRING("var") : SKD_STRING("let"), (SKDUint64)value);
  ek_wgsl_type(w, stream, skd_ir_value_type(frame->function, value));
  skd_stream_print(stream, init ? SKD_STRING(" = ") : SKD_STRING(";\n"));
}

// A value of a type that is not a vector where a vector is wanted: splatted.
static void ek_wgsl_splat(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, SKDLength index, const SKDType *like) {
  const SKDType *type = ek_wgsl_operand_type(w, inst, index);
  if (like->kind == SKD_TYPE_KIND_VECTOR && type->kind != SKD_TYPE_KIND_VECTOR) {
    ek_wgsl_type(w, stream, like);
    skd_stream_print_char(stream, '(');
    ek_wgsl_operand(w, stream, inst, index);
    skd_stream_print_char(stream, ')');
  } else {
    ek_wgsl_operand(w, stream, inst, index);
  }
}

// An operand converted to u32 (a vector of u32 when it is a vector): shift amounts, bit offsets and counts.
static void ek_wgsl_as_u32(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, SKDLength index) {
  const SKDType *type = ek_wgsl_operand_type(w, inst, index);
  SKDScalarType scalar = skd_type_scalar_of(type);
  if (scalar.kind == SKD_SCALAR_KIND_UINT) {
    ek_wgsl_operand(w, stream, inst, index);
    return;
  }
  if (type->kind == SKD_TYPE_KIND_VECTOR) skd_fmt(stream, "vec{}<u32>(", (SKDUint64)skd_type_lanes(type));
  else skd_stream_print(stream, SKD_STRING("u32("));
  ek_wgsl_operand(w, stream, inst, index);
  skd_stream_print_char(stream, ')');
}

static void ek_wgsl_call_operands(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, const char *name) {
  skd_fmt(stream, "{}(", ek_wgsl_str(name));
  SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
  for (SKDLength n = skd_slice_length(skd_ir_operands(inst)), i = first; i < n; i++) {
    if (i != first) skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, i);
  }
  skd_stream_print_char(stream, ')');
}

// Builtin functions by opcode (empty: written another way, or not in WGSL).
static const char *ek_wgsl_function(SKDIROpcode opcode) {
  switch (opcode) {
  case SKD_IR_IMIN: case SKD_IR_UMIN: case SKD_IR_FMIN: return "min";
  case SKD_IR_IMAX: case SKD_IR_UMAX: case SKD_IR_FMAX: return "max";
  case SKD_IR_FABS: case SKD_IR_IABS: return "abs";
  case SKD_IR_FSIGN: case SKD_IR_ISIGN: return "sign";
  case SKD_IR_FFLOOR: return "floor";
  case SKD_IR_FTRUNC: return "trunc";
  case SKD_IR_FMA: return "fma";
  case SKD_IR_FROUND: return "round"; // WGSL rounds half to even
  case SKD_IR_FCEIL: return "ceil";
  case SKD_IR_FFRACT: return "fract";
  case SKD_IR_FRADIANS: return "radians";
  case SKD_IR_FDEGREES: return "degrees";
  case SKD_IR_FSIN: return "sin";
  case SKD_IR_FCOS: return "cos";
  case SKD_IR_FTAN: return "tan";
  case SKD_IR_FASIN: return "asin";
  case SKD_IR_FACOS: return "acos";
  case SKD_IR_FATAN: return "atan";
  case SKD_IR_FSINH: return "sinh";
  case SKD_IR_FCOSH: return "cosh";
  case SKD_IR_FTANH: return "tanh";
  case SKD_IR_FASINH: return "asinh";
  case SKD_IR_FACOSH: return "acosh";
  case SKD_IR_FATANH: return "atanh";
  case SKD_IR_FATAN2: return "atan2";
  case SKD_IR_FPOW: return "pow";
  case SKD_IR_FEXP: return "exp";
  case SKD_IR_FLOG: return "log";
  case SKD_IR_FEXP2: return "exp2";
  case SKD_IR_FLOG2: return "log2";
  case SKD_IR_FSQRT: return "sqrt";
  case SKD_IR_FRSQRT: return "inverseSqrt";
  case SKD_IR_FCLAMP: case SKD_IR_UCLAMP: case SKD_IR_ICLAMP: return "clamp";
  case SKD_IR_FSATURATE: return "saturate";
  case SKD_IR_FMIX: return "mix";
  case SKD_IR_FSTEP: return "step";
  case SKD_IR_FSMOOTHSTEP: return "smoothstep";
  case SKD_IR_FLDEXP: return "ldexp";
  case SKD_IR_FLENGTH: return "length";
  case SKD_IR_FDIST: return "distance";
  case SKD_IR_FNORMALIZE: return "normalize";
  case SKD_IR_FFACEFORWARD: return "faceForward";
  case SKD_IR_FREFLECT: return "reflect";
  case SKD_IR_FREFRACT: return "refract";
  case SKD_IR_MFDET: return "determinant";
  case SKD_IR_PACKSNORM4X8: return "pack4x8snorm";
  case SKD_IR_PACKUNORM4X8: return "pack4x8unorm";
  case SKD_IR_PACKSNORM2X16: return "pack2x16snorm";
  case SKD_IR_PACKUNORM2X16: return "pack2x16unorm";
  case SKD_IR_PACKHALF2X16: return "pack2x16float";
  case SKD_IR_UNPACKSNORM4X8: return "unpack4x8snorm";
  case SKD_IR_UNPACKUNORM4X8: return "unpack4x8unorm";
  case SKD_IR_UNPACKSNORM2X16: return "unpack2x16snorm";
  case SKD_IR_UNPACKUNORM2X16: return "unpack2x16unorm";
  case SKD_IR_UNPACKHALF2X16: return "unpack2x16float";
  case SKD_IR_FDOT: return "dot";
  case SKD_IR_FCROSS: return "cross";
  case SKD_IR_MTRANSPOSE: return "transpose";
  case SKD_IR_DPDX: return "dpdx";
  case SKD_IR_DPDY: return "dpdy";
  case SKD_IR_DPDXFINE: return "dpdxFine";
  case SKD_IR_DPDYFINE: return "dpdyFine";
  case SKD_IR_DPDXCOARSE: return "dpdxCoarse";
  case SKD_IR_DPDYCOARSE: return "dpdyCoarse";
  case SKD_IR_FWIDTH: return "fwidth";
  case SKD_IR_FWIDTHFINE: return "fwidthFine";
  case SKD_IR_FWIDTHCOARSE: return "fwidthCoarse";
  case SKD_IR_ANY: return "any";
  case SKD_IR_ALL: return "all";
  case SKD_IR_BREV: return "reverseBits";
  case SKD_IR_ICLZ: return "countLeadingZeros";
  case SKD_IR_ICTZ: return "countTrailingZeros";
  default: return "";
  }
}

// Infix operators by opcode (empty: not one).
static const char *ek_wgsl_operator(SKDIROpcode opcode) {
  switch (opcode) {
  case SKD_IR_IADD: case SKD_IR_FADD: return "+";
  case SKD_IR_ISUB: case SKD_IR_FSUB: return "-";
  case SKD_IR_IMUL: case SKD_IR_FMUL: case SKD_IR_MFMUL: return "*";
  case SKD_IR_IDIV: case SKD_IR_UDIV: case SKD_IR_FDIV: return "/";
  case SKD_IR_IREM: case SKD_IR_UREM: case SKD_IR_FREM: return "%";
  case SKD_IR_BAND: return "&";
  case SKD_IR_BOR: return "|";
  case SKD_IR_BXOR: return "^";
  case SKD_IR_IEQ: case SKD_IR_FEQ: case SKD_IR_BEQ: return "==";
  case SKD_IR_INE: case SKD_IR_FNE: case SKD_IR_BNE: return "!=";
  case SKD_IR_ILT: case SKD_IR_ULT: case SKD_IR_FLT: return "<";
  case SKD_IR_ILEQ: case SKD_IR_ULEQ: case SKD_IR_FLEQ: return "<=";
  case SKD_IR_IGT: case SKD_IR_UGT: case SKD_IR_FGT: return ">";
  case SKD_IR_IGEQ: case SKD_IR_UGEQ: case SKD_IR_FGEQ: return ">=";
  default: return "";
  }
}

// Textures.

typedef struct {
  u32 texture, sampler; // globals; sampler ~0u: none
} ek_wgsl_image_t;

static u32 ek_wgsl_global_of(ek_wgsl_t *w, SKDIRValue value) {
  const SKDIRInst *def = skd_ir_value_def(w->base.function, value);
  if (def && skd_ir_opcode(def) == SKD_IR_GLOBAL) return skd_ir_index(def, 0);
  if (def && skd_ir_opcode(def) == SKD_IR_NURI) {
    ek_wgsl_fail(w, "a bindless texture or sampler: WebGPU has none (the web uses Ek.Bindless=false)");
  } else {
    ek_wgsl_fail(w, "a texture or sampler that isn't bound: WGSL keeps none in variables");
  }
  return 0;
}

static ek_wgsl_image_t ek_wgsl_image(ek_wgsl_t *w, SKDIRValue value) {
  const SKDIRInst *def = skd_ir_value_def(w->base.function, value);
  if (def && skd_ir_opcode(def) == SKD_IR_SAMPLED) {
    return (ek_wgsl_image_t){ ek_wgsl_global_of(w, skd_ir_index(def, 0)), ek_wgsl_global_of(w, skd_ir_index(def, 1)) };
  }
  u32 global = ek_wgsl_global_of(w, value);
  const SKDIRGlobal *g = skd_slice_load(w->base.module->globals, global);
  if (skd_type_is_sampled(g->symbol.type)) {
    ek_wgsl_fail(w, "'{}' is a texture and sampler in one: WebGPU binds them apart", g->symbol.type);
  }
  return (ek_wgsl_image_t){ global, ~0u };
}

static u64 ek_wgsl_bound_key(ek_wgsl_t *w, u32 global_id) {
  const SKDIRGlobal *g = skd_slice_load(w->base.module->globals, global_id);
  u64 set = skd_ir_bind_row((SKDIRBind)g->binding.kind)->set;
  return set << 32 | skd_ir_bind_slot(w->counts, g->binding);
}

static ek_wgsl_bound_t *ek_wgsl_bound(ek_wgsl_t *w, u32 global_id) {
  u64 key = ek_wgsl_bound_key(w, global_id);
  const SKDIRGlobal *g = skd_slice_load(w->base.module->globals, global_id);
  bool buffer = g->binding.kind == SKD_IR_BIND_CONSTANT || g->binding.kind == SKD_IR_BIND_STORAGE;
  u32 others = 0;
  for (SKDLength n = skd_vec_length(w->bound), i = 0; i < n; i++) {
    if (w->bound[i].key != key) continue;
    const SKDIRGlobal *had = skd_slice_load(w->base.module->globals, w->bound[i].global);
    if (!buffer || had->symbol.type == g->symbol.type) return &w->bound[i]; // types are interned
    others++;
  }
  ek_wgsl_bound_t b = { key, global_id, false, false, false, others };
  skd_vec_push(w->base.ctx, w->bound, b);
  return &w->bound[skd_vec_length(w->bound) - 1];
}

static void ek_wgsl_bound_name(ek_wgsl_t *w, SKDStream *stream, u32 global_id) {
  const SKDIRGlobal *g = skd_slice_load(w->base.module->globals, global_id);
  u64 key = ek_wgsl_bound_key(w, global_id);
  u32 others = ek_wgsl_bound(w, global_id)->others;
  skd_fmt(stream, "ek_{}_{}_{}", skd_ir_bind_row((SKDIRBind)g->binding.kind)->name, key >> 32, key & 0xffffffffu);
  if (others) skd_fmt(stream, "_{}", (SKDUint64)others);
}

static void ek_wgsl_texture_type(ek_wgsl_t *w, SKDStream *stream, const SKDType *type, bool depth) {
  SKDImageType image = type->as.image;
  if (image.kind == SKD_IMAGE_STORAGE) ek_wgsl_fail(w, "storage textures are not in the WGSL target yet");
  static const SKDString DIMS[] = { SKD_STRING_INIT(""), SKD_STRING_INIT("1d"), SKD_STRING_INIT("2d"),
                                    SKD_STRING_INIT("3d"), SKD_STRING_INIT(""), SKD_STRING_INIT(""),
                                    SKD_STRING_INIT("cube") };
  SKDString dim = image.dimensions < 7 ? DIMS[image.dimensions] : SKD_STRING("");
  if (skd_string_length(dim) == 0) ek_wgsl_fail(w, "WGSL has no texture like '{}'", type);
  SKDString array = image.layered ? SKD_STRING("_array") : SKD_STRING("");
  if (depth) {
    skd_fmt(stream, "texture_depth_{}{}{}", image.multisampled ? SKD_STRING("multisampled_") : SKD_STRING(""), dim,
            array);
    return;
  }
  skd_fmt(stream, "texture_{}{}{}<", image.multisampled ? SKD_STRING("multisampled_") : SKD_STRING(""), dim, array);
  ek_wgsl_scalar(w, stream, skd_type_texel(type));
  skd_stream_print_char(stream, '>');
}

// The coordinates of a sample: WGSL takes a layer apart, as an integer (rounded as Vulkan rounds it).
static void ek_wgsl_coordinates(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, const SKDType *image,
                                SKDLength index, bool integer) {
  if (!image->as.image.layered) {
    ek_wgsl_operand(w, stream, inst, index);
    return;
  }
  static const char *lanes[] = { "", "x", "xy", "xyz" };
  u32 n = skd_type_coordinates(image);
  ek_wgsl_operand(w, stream, inst, index);
  skd_fmt(stream, ".{}, ", ek_wgsl_str(lanes[n]));
  if (integer) {
    ek_wgsl_operand(w, stream, inst, index);
    skd_fmt(stream, ".{}", ek_wgsl_str(n == 1 ? "y" : n == 2 ? "z" : "w"));
  } else {
    skd_stream_print(stream, SKD_STRING("i32(round("));
    ek_wgsl_operand(w, stream, inst, index);
    skd_fmt(stream, ".{}))", ek_wgsl_str(n == 1 ? "y" : n == 2 ? "z" : "w"));
  }
}

static void ek_wgsl_texture_args(ek_wgsl_t *w, SKDStream *stream, ek_wgsl_image_t image) {
  ek_wgsl_bound_name(w, stream, image.texture);
  if (image.sampler != ~0u) {
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_bound_name(w, stream, image.sampler);
  }
}

static void ek_wgsl_sample(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst) {
  SKDIROpcode opcode = skd_ir_opcode(inst);
  if (skd_ir_dense(opcode) != opcode) ek_wgsl_fail(w, "WGSL has no sparse textures");
  SKDIROpcode uncompared = skd_ir_uncompared(opcode);
  bool compared = uncompared != opcode;
  SKDLength mask = skd_ir_image_mask(opcode);
  SKDLength count = skd_slice_length(skd_ir_operands(inst));
  u32 bits = skd_ir_index(inst, mask);
  SKDLength bias = skd_ir_image_operand(inst, SKD_IR_IMAGE_BIAS);
  SKDLength level = skd_ir_image_operand(inst, SKD_IR_IMAGE_LEVEL);
  SKDLength grad = skd_ir_image_operand(inst, SKD_IR_IMAGE_GRAD);
  SKDLength offset = skd_ir_image_operand(inst, SKD_IR_IMAGE_OFFSET);
  if (bits & (SKD_IR_IMAGE_OFFSETS | SKD_IR_IMAGE_CLAMP)) ek_wgsl_fail(w, "WGSL has no sample with several offsets or a clamped level");
  ek_wgsl_image_t image = ek_wgsl_image(w, skd_ir_index(inst, 0));
  const SKDType *type = skd_slice_load(w->base.module->globals, image.texture)->symbol.type;
  bool depth = ek_wgsl_bound(w, image.texture)->compared;
  const SKDType *result = ek_wgsl_type_of(w, skd_ir_result(inst));
  // A depth texture sampled without a comparison gives one f32 in WGSL: as Vulkan's (d, 0, 0, 1).
  bool widen = depth && !compared && uncompared != SKD_IR_GATHER && result->kind == SKD_TYPE_KIND_VECTOR;
  if (widen) skd_stream_print(stream, SKD_STRING("vec4<f32>("));
  if (uncompared == SKD_IR_GATHER) {
    skd_stream_print(stream, compared ? SKD_STRING("textureGatherCompare(") : SKD_STRING("textureGather("));
    if (!compared && !depth) {
      ek_wgsl_constant_operand(w, stream, inst, 2);
      skd_stream_print(stream, SKD_STRING(", "));
    }
  } else if (compared) {
    // Vulkan's comparison at a level: WGSL compares at level 0 only.
    skd_stream_print(stream, uncompared == SKD_IR_SAMPLE ? SKD_STRING("textureSampleCompare(") : SKD_STRING("textureSampleCompareLevel("));
    if (uncompared != SKD_IR_SAMPLE && (level >= count || !skd_ir_is_literal_at(inst, level) ||
                                         skd_ir_literal_imm(&SKD_TYPE_F32, skd_ir_operand(inst, level)) != 0)) {
      ek_wgsl_fail(w, "WGSL compares at level 0 only");
    }
  } else if (uncompared == SKD_IR_SAMPLE) {
    skd_stream_print(stream, bias < count ? SKD_STRING("textureSampleBias(") : SKD_STRING("textureSample("));
  } else {
    skd_stream_print(stream, grad < count ? SKD_STRING("textureSampleGrad(") : SKD_STRING("textureSampleLevel("));
  }
  ek_wgsl_texture_args(w, stream, image);
  skd_stream_print(stream, SKD_STRING(", "));
  ek_wgsl_coordinates(w, stream, inst, type, 1, false);
  if (compared) {
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 2);
  } else if (uncompared == SKD_IR_SAMPLE && bias < count) {
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, bias);
  } else if (uncompared == SKD_IR_SAMPLELOD && grad < count) {
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, grad);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, grad + 1);
  } else if (uncompared == SKD_IR_SAMPLELOD) {
    skd_stream_print(stream, SKD_STRING(", "));
    if (depth) skd_stream_print(stream, SKD_STRING("i32("));
    if (level < count) ek_wgsl_operand(w, stream, inst, level);
    else skd_stream_print(stream, SKD_STRING("0.0f"));
    if (depth) skd_stream_print_char(stream, ')');
  }
  if (offset < count) {
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_constant_operand(w, stream, inst, offset);
  }
  skd_stream_print_char(stream, ')');
  if (widen) skd_stream_print(stream, SKD_STRING(", 0.0f, 0.0f, 1.0f)"));
}

static void ek_wgsl_fetch(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst) {
  ek_wgsl_image_t image = ek_wgsl_image(w, skd_ir_index(inst, 0));
  const SKDType *type = skd_slice_load(w->base.module->globals, image.texture)->symbol.type;
  bool depth = ek_wgsl_bound(w, image.texture)->compared;
  if (depth) skd_stream_print(stream, SKD_STRING("vec4<f32>("));
  skd_stream_print(stream, SKD_STRING("textureLoad("));
  ek_wgsl_bound_name(w, stream, image.texture);
  skd_stream_print(stream, SKD_STRING(", "));
  ek_wgsl_coordinates(w, stream, inst, type, 1, true);
  skd_stream_print(stream, SKD_STRING(", "));
  if (skd_slice_length(skd_ir_operands(inst)) == 3) ek_wgsl_operand(w, stream, inst, 2);
  else skd_stream_print(stream, SKD_STRING("0"));
  skd_stream_print_char(stream, ')');
  if (depth) skd_stream_print(stream, SKD_STRING(", 0.0f, 0.0f, 1.0f)"));
}

static void ek_wgsl_query(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst) {
  SKDIROpcode opcode = skd_ir_opcode(inst);
  ek_wgsl_image_t image = ek_wgsl_image(w, skd_ir_index(inst, 0));
  const SKDType *type = skd_slice_load(w->base.module->globals, image.texture)->symbol.type;
  const SKDType *result = ek_wgsl_type_of(w, skd_ir_result(inst));
  ek_wgsl_type(w, stream, result);
  skd_stream_print_char(stream, '(');
  if (opcode == SKD_IR_QUERYSIZE) {
    skd_stream_print(stream, SKD_STRING("textureDimensions("));
    ek_wgsl_bound_name(w, stream, image.texture);
    if (skd_type_is_mipmapped(type)) {
      skd_stream_print(stream, SKD_STRING(", "));
      if (skd_slice_length(skd_ir_operands(inst)) == 2) ek_wgsl_operand(w, stream, inst, 1);
      else skd_stream_print(stream, SKD_STRING("0"));
    }
    skd_stream_print_char(stream, ')');
    if (type->as.image.layered) {
      skd_stream_print(stream, SKD_STRING(", textureNumLayers("));
      ek_wgsl_bound_name(w, stream, image.texture);
      skd_stream_print_char(stream, ')');
    }
  } else {
    skd_stream_print(stream, opcode == SKD_IR_QUERYLEVELS ? SKD_STRING("textureNumLevels(") : SKD_STRING("textureNumSamples("));
    ek_wgsl_bound_name(w, stream, image.texture);
    skd_stream_print_char(stream, ')');
  }
  skd_stream_print_char(stream, ')');
}

// Expressions.

static void ek_wgsl_binary(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst, const char *symbol) {
  SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
  const SKDType *left = ek_wgsl_operand_type(w, inst, first);
  const SKDType *right = ek_wgsl_operand_type(w, inst, first + 1);
  const SKDType *wide = left->kind == SKD_TYPE_KIND_VECTOR ? left : right;
  // Mixed vector and scalar: WGSL's arithmetic takes them; comparisons and bit operations don't.
  bool splat = wide->kind == SKD_TYPE_KIND_VECTOR && (left->kind != right->kind) &&
               !(symbol[0] == '+' || symbol[0] == '-' || symbol[0] == '*' || symbol[0] == '/' || symbol[0] == '%');
  skd_stream_print_char(stream, '(');
  if (splat) ek_wgsl_splat(w, stream, inst, first, wide);
  else ek_wgsl_operand(w, stream, inst, first);
  skd_fmt(stream, " {} ", ek_wgsl_str(symbol));
  if (splat) ek_wgsl_splat(w, stream, inst, first + 1, wide);
  else ek_wgsl_operand(w, stream, inst, first + 1);
  skd_stream_print_char(stream, ')');
}

static void ek_wgsl_expression(ek_wgsl_t *w, SKDStream *stream, const SKDIRInst *inst) {
  SKDIROpcode opcode = skd_ir_opcode(inst);
  SKDIRValues operands = skd_ir_operands(inst);
  SKDLength count = skd_slice_length(operands);
  SKDLength first = skd_ir_names_type(opcode);
  const SKDType *type = ek_wgsl_type_of(w, skd_ir_result(inst));
  switch (opcode) {
  case SKD_IR_FMUL:
    // Element by element on two matrices: WGSL's * is the product, so column by column.
    if (ek_wgsl_operand_type(w, inst, 0)->kind == SKD_TYPE_KIND_MATRIX &&
        ek_wgsl_operand_type(w, inst, 1)->kind == SKD_TYPE_KIND_MATRIX) {
      ek_wgsl_type(w, stream, type);
      skd_stream_print_char(stream, '(');
      for (u32 c = 0, n = skd_type_cols(type); c < n; c++) {
        if (c) skd_stream_print(stream, SKD_STRING(", "));
        ek_wgsl_operand(w, stream, inst, 0);
        skd_fmt(stream, "[{}] * ", (SKDUint64)c);
        ek_wgsl_operand(w, stream, inst, 1);
        skd_fmt(stream, "[{}]", (SKDUint64)c);
      }
      skd_stream_print_char(stream, ')');
      return;
    }
    break;
  case SKD_IR_ISHL: case SKD_IR_ISHR: case SKD_IR_USHR: {
    const SKDType *left = ek_wgsl_operand_type(w, inst, 0);
    const SKDType *right = ek_wgsl_operand_type(w, inst, 1);
    skd_stream_print_char(stream, '(');
    if (right->kind == SKD_TYPE_KIND_VECTOR && left->kind != SKD_TYPE_KIND_VECTOR) ek_wgsl_splat(w, stream, inst, 0, right);
    else ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, opcode == SKD_IR_ISHL ? SKD_STRING(" << ") : SKD_STRING(" >> "));
    // The amount is u32 in WGSL, and a vector when the value is one.
    if (left->kind == SKD_TYPE_KIND_VECTOR && right->kind != SKD_TYPE_KIND_VECTOR) {
      skd_fmt(stream, "vec{}<u32>(", (SKDUint64)skd_type_lanes(left));
      ek_wgsl_as_u32(w, stream, inst, 1);
      skd_stream_print_char(stream, ')');
    } else {
      ek_wgsl_as_u32(w, stream, inst, 1);
    }
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_INEG: case SKD_IR_FNEG:
    if (skd_type_scalar_of(type).kind == SKD_SCALAR_KIND_UINT) {
      skd_stream_print(stream, SKD_STRING("(0u - "));
    } else {
      skd_stream_print(stream, SKD_STRING("(-"));
    }
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, ')');
    return;
  case SKD_IR_BNOT:
    skd_stream_print(stream, SKD_STRING("(~"));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, ')');
    return;
  case SKD_IR_LNOT:
    skd_stream_print(stream, SKD_STRING("(!"));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, ')');
    return;
  case SKD_IR_LAND: case SKD_IR_LOR: {
    bool vector = type->kind == SKD_TYPE_KIND_VECTOR;
    const char *symbol = opcode == SKD_IR_LAND ? (vector ? "&" : "&&") : (vector ? "|" : "||");
    if (vector) {
      skd_stream_print_char(stream, '(');
      ek_wgsl_splat(w, stream, inst, 0, type);
      skd_fmt(stream, " {} ", ek_wgsl_str(symbol));
      ek_wgsl_splat(w, stream, inst, 1, type);
      skd_stream_print_char(stream, ')');
    } else {
      ek_wgsl_binary(w, stream, inst, symbol);
    }
    return;
  }
  case SKD_IR_ILSB: case SKD_IR_IMSB: case SKD_IR_UMSB: case SKD_IR_BCOUNT: {
    const char *name = opcode == SKD_IR_ILSB ? "firstTrailingBit" : opcode == SKD_IR_BCOUNT ? "countOneBits" : "firstLeadingBit";
    ek_wgsl_type(w, stream, type);
    skd_stream_print_char(stream, '(');
    ek_wgsl_call_operands(w, stream, inst, name);
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_BFI: case SKD_IR_IBFE: case SKD_IR_UBFE: {
    skd_stream_print(stream, opcode == SKD_IR_BFI ? SKD_STRING("insertBits(") : SKD_STRING("extractBits("));
    for (SKDLength i = 0; i < count; i++) {
      if (i) skd_stream_print(stream, SKD_STRING(", "));
      if (i + 2 < count) ek_wgsl_splat(w, stream, inst, i, type);
      else ek_wgsl_as_u32(w, stream, inst, i);
    }
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_IMIN3: case SKD_IR_UMIN3: case SKD_IR_FMIN3: case SKD_IR_IMAX3: case SKD_IR_UMAX3: case SKD_IR_FMAX3: {
    const char *name = opcode == SKD_IR_IMIN3 || opcode == SKD_IR_UMIN3 || opcode == SKD_IR_FMIN3 ? "min" : "max";
    skd_fmt(stream, "{}({}(", ek_wgsl_str(name), ek_wgsl_str(name));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING("), "));
    ek_wgsl_operand(w, stream, inst, 2);
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_IMED3: case SKD_IR_UMED3: case SKD_IR_FMED3:
    // max(min(a, b), min(max(a, b), c))
    skd_stream_print(stream, SKD_STRING("max(min("));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING("), min(max("));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING("), "));
    ek_wgsl_operand(w, stream, inst, 2);
    skd_stream_print(stream, SKD_STRING("))"));
    return;
  case SKD_IR_DOT4ADDI8: case SKD_IR_DOT4ADDU8:
    skd_stream_print(stream, opcode == SKD_IR_DOT4ADDI8 ? SKD_STRING("(dot4I8Packed(") : SKD_STRING("(dot4U8Packed("));
    ek_wgsl_as_u32(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_as_u32(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING(") + "));
    ek_wgsl_operand(w, stream, inst, 2);
    skd_stream_print_char(stream, ')');
    return;
  case SKD_IR_FCANONICALIZE: ek_wgsl_operand(w, stream, inst, 0); return;
  case SKD_IR_SELECT: {
    // select(false, true, condition); a scalar condition picks whole vectors.
    const SKDType *test = ek_wgsl_operand_type(w, inst, 0);
    const SKDType *like = test->kind == SKD_TYPE_KIND_VECTOR ? type : test;
    skd_stream_print(stream, SKD_STRING("select("));
    if (like->kind == SKD_TYPE_KIND_VECTOR) ek_wgsl_splat(w, stream, inst, 2, type);
    else ek_wgsl_operand(w, stream, inst, 2);
    skd_stream_print(stream, SKD_STRING(", "));
    if (like->kind == SKD_TYPE_KIND_VECTOR) ek_wgsl_splat(w, stream, inst, 1, type);
    else ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_CONVERT: case SKD_IR_CONSTRUCT:
    ek_wgsl_type(w, stream, type);
    skd_stream_print_char(stream, '(');
    for (SKDLength i = first; i < count; i++) {
      if (i != first) skd_stream_print(stream, SKD_STRING(", "));
      ek_wgsl_operand(w, stream, inst, i);
    }
    skd_stream_print_char(stream, ')');
    return;
  case SKD_IR_BITCAST: {
    const SKDType *from = ek_wgsl_operand_type(w, inst, 1);
    if (skd_type_is_handle(from) || skd_type_is_handle(type)) {
      ek_wgsl_fail(w, "a handle made from bits: WebGPU has no bindless (the web uses Ek.Bindless=false)");
    }
    if (skd_type_scalar_of(from).kind == skd_type_scalar_of(type).kind) {
      ek_wgsl_operand(w, stream, inst, 1);
      return;
    }
    skd_stream_print(stream, SKD_STRING("bitcast<"));
    ek_wgsl_type(w, stream, type);
    skd_stream_print(stream, SKD_STRING(">("));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print_char(stream, ')');
    return;
  }
  case SKD_IR_EXTRACT: {
    SKDLength last = count - 1;
    ek_wgsl_index_t index = { skd_ir_is_literal_at(inst, last), skd_ir_index(inst, last) };
    ek_wgsl_operand(w, stream, inst, 0);
    ek_wgsl_member(w, stream, ek_wgsl_operand_type(w, inst, 0), index);
    return;
  }
  case SKD_IR_SHUFFLE: {
    static const char lanes[] = "xyzw";
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, '.');
    for (u32 n = skd_type_lanes(type), i = 0; i < n; i++) {
      skd_stream_print_char(stream, (SKDUint8)lanes[(skd_ir_index(inst, 1) >> (i * 2)) & 3]);
    }
    return;
  }
  case SKD_IR_LOAD: ek_wgsl_reference(w, stream, skd_ir_index(inst, 0)); return;
  case SKD_IR_INPUT: {
    u32 context = skd_ir_index(inst, 0);
    SKDString name = skd_ir_context_row((SKDIRContext)(context))->name;
    if (w->in_entry) {
      ek_wgsl_type(w, stream, w->contexts[context]);
      skd_fmt(stream, "(ek_b_{})", name);
    } else {
      skd_fmt(stream, "ek_ctx_{}", name);
    }
    return;
  }
  case SKD_IR_SAMPLE: case SKD_IR_SAMPLELOD: case SKD_IR_GATHER: case SKD_IR_SAMPLECMP: case SKD_IR_SAMPLECMPLOD:
  case SKD_IR_GATHERCMP:
    ek_wgsl_sample(w, stream, inst);
    return;
  case SKD_IR_IMGLOAD: ek_wgsl_fetch(w, stream, inst); return;
  case SKD_IR_QUERYSIZE: case SKD_IR_QUERYLEVELS: case SKD_IR_QUERYSAMPLES: ek_wgsl_query(w, stream, inst); return;
  default: break;
  }
  const char *symbol = ek_wgsl_operator(opcode);
  const char *name = ek_wgsl_function(opcode);
  if (symbol[0]) {
    ek_wgsl_binary(w, stream, inst, symbol);
  } else if (name[0]) {
    // WGSL's builtins take vectors and scalars alike where they mix (clamp, mix, step...) only per lane: splat the
    // scalars of a vector call.
    skd_fmt(stream, "{}(", ek_wgsl_str(name));
    bool lanewise = opcode != SKD_IR_FDOT && opcode != SKD_IR_FLENGTH && opcode != SKD_IR_FDIST &&
                    opcode != SKD_IR_ANY && opcode != SKD_IR_ALL && opcode != SKD_IR_FLDEXP &&
                    opcode != SKD_IR_FREFRACT && opcode != SKD_IR_FCROSS && opcode != SKD_IR_MFDET &&
                    opcode != SKD_IR_MTRANSPOSE && opcode != SKD_IR_FSTEP && opcode != SKD_IR_FSMOOTHSTEP &&
                    (opcode < SKD_IR_PACKSNORM4X8 || opcode > SKD_IR_UNPACKHALF2X16);
    for (SKDLength i = first; i < count; i++) {
      if (i != first) skd_stream_print(stream, SKD_STRING(", "));
      if (lanewise && type->kind == SKD_TYPE_KIND_VECTOR) ek_wgsl_splat(w, stream, inst, i, type);
      else ek_wgsl_operand(w, stream, inst, i);
    }
    skd_stream_print_char(stream, ')');
  } else {
    ek_wgsl_fail(w, "the WGSL target does not have '{}' yet", SKD_IR_OPCODES[opcode].name);
  }
}

// Statements.

static void ek_wgsl_assign_phis(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRInsts *phis,
                                SKDLength edge) {
  for skd_slice_each(const SKDIRSlot, slot, *phis) {
    const SKDIRInst *phi = slot->inst;
    SKDIRValue to = skd_ir_result(phi);
    if (skd_ir_is_literal_at(phi, edge) || to != skd_ir_index(phi, edge)) {
      ek_wgsl_line(stream, frame, "r{} = ", (SKDUint64)to);
      ek_wgsl_operand(w, stream, phi, edge);
      skd_stream_print(stream, SKD_STRING(";\n"));
    }
  }
}

// The phis at the top of a loop, all assigned at a continue: through temporaries when one reads another.
static void ek_wgsl_continue(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, SKDLength edge) {
  const SKDIRBlock *body = skd_ir_block(frame->function, frame->loop, 0);
  SKDIRInsts phis = { skd_slice_data(body->insts), skd_ir_count_phis(body, 0) };
  bool clash = false;
  for skd_slice_each(const SKDIRSlot, a, phis) {
    for skd_slice_each(const SKDIRSlot, b, phis) {
      clash = clash || (a != b && !skd_ir_is_literal_at(b->inst, edge) &&
                        skd_ir_index(b->inst, edge) == skd_ir_result(a->inst));
    }
  }
  if (!clash) {
    ek_wgsl_assign_phis(w, stream, frame, &phis, edge);
    return;
  }
  for skd_slice_each(const SKDIRSlot, slot, phis) {
    ek_wgsl_line(stream, frame, "let r{}_t = ", (SKDUint64)skd_ir_result(slot->inst));
    ek_wgsl_operand(w, stream, slot->inst, edge);
    skd_stream_print(stream, SKD_STRING(";\n"));
  }
  for skd_slice_each(const SKDIRSlot, slot, phis) {
    SKDIRValue phi = skd_ir_result(slot->inst);
    ek_wgsl_line(stream, frame, "r{} = r{}_t;\n", (SKDUint64)phi, (SKDUint64)phi);
  }
}

static void ek_wgsl_if(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRBlock *block,
                       SKDLength index) {
  const SKDIRInst *inst = skd_slice_addr(block->insts, index)->inst;
  const SKDIRBlock *then = skd_ir_block(frame->function, inst, 0);
  const SKDIRBlock *otherwise = skd_ir_block(frame->function, inst, 1);
  ek_wgsl_frame_t inner = *frame;
  inner.depth = frame->depth + 1;
  SKDLength n_joins = skd_ir_count_phis(block, index + 1);
  inner.joins = (SKDIRInsts){ skd_slice_addr(block->insts, index + 1), n_joins };
  for skd_slice_each(const SKDIRSlot, join, inner.joins) ek_wgsl_declare(w, stream, frame, skd_ir_result(join->inst), true, false);
  ek_wgsl_line(stream, frame, "if ");
  ek_wgsl_operand(w, stream, inst, 0);
  skd_stream_print(stream, SKD_STRING(" {\n"));
  inner.arm = 0;
  ek_wgsl_block(w, stream, &inner, then);
  if (skd_slice_length(otherwise->insts) != 1 || n_joins != 0 ||
      skd_ir_opcode(skd_slice_data(otherwise->insts)->inst) != SKD_IR_YIELD) {
    ek_wgsl_line(stream, frame, "}} else {{\n");
    inner.arm = 1;
    ek_wgsl_block(w, stream, &inner, otherwise);
  }
  ek_wgsl_line(stream, frame, "}}\n");
}

static void ek_wgsl_loop(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRBlock *block,
                         SKDLength index) {
  const SKDIRInst *inst = skd_slice_addr(block->insts, index)->inst;
  const SKDIRBlock *body = skd_ir_block(frame->function, inst, 0);
  ek_wgsl_frame_t inner = *frame;
  inner.depth = frame->depth + 1;
  inner.loop = inst;
  SKDLength n_exits = skd_ir_count_phis(block, index + 1);
  inner.exits = (SKDIRInsts){ skd_slice_addr(block->insts, index + 1), n_exits };
  for (SKDLength n = skd_ir_count_phis(body, 0), i = 0; i < n; i++) {
    const SKDIRInst *head = skd_slice_addr(body->insts, i)->inst;
    ek_wgsl_declare(w, stream, frame, skd_ir_result(head), true, true);
    ek_wgsl_operand(w, stream, head, 0);
    skd_stream_print(stream, SKD_STRING(";\n"));
  }
  for skd_slice_each(const SKDIRSlot, exit, inner.exits) ek_wgsl_declare(w, stream, frame, skd_ir_result(exit->inst), true, false);
  ek_wgsl_line(stream, frame, "loop {{\n");
  ek_wgsl_block(w, stream, &inner, body);
  ek_wgsl_line(stream, frame, "}}\n");
}

static void ek_wgsl_return(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRInst *inst) {
  SKDLength count = skd_slice_length(skd_ir_operands(inst));
  if (!frame->entry) {
    if (count > 1) ek_wgsl_fail(w, "functions with several results are not in the WGSL target yet");
    ek_wgsl_line(stream, frame, "return");
    if (count == 1) {
      skd_stream_print_char(stream, ' ');
      ek_wgsl_operand(w, stream, inst, 0);
    }
    skd_stream_print(stream, SKD_STRING(";\n"));
    return;
  }
  SKDIRBindings outputs = frame->function->outputs;
  if (skd_slice_length(outputs) == 0) {
    ek_wgsl_line(stream, frame, "return;\n");
    return;
  }
  const SKDType *result = skd_type_result(frame->function->symbol.type);
  ek_wgsl_line(stream, frame, "return ek_out_{}(", frame->function->symbol.name);
  for skd_slice_enumerate(i, outputs) {
    if (i) skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print_char(stream, '.');
    ek_wgsl_field(stream, result, i);
  }
  skd_stream_print(stream, SKD_STRING(");\n"));
}

static void ek_wgsl_call(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRInst *inst) {
  SKDIRValues operands = skd_ir_operands(inst);
  SKDIRValue result = skd_ir_result(inst);
  u32 function_id = skd_ir_index(inst, 0);
  const SKDIRFunction *callee = skd_slice_load(w->base.module->functions, function_id);
  SKDTypes params = skd_type_params(callee->symbol.type);
  u32 n_results = skd_ir_result_count(w->base.module, frame->function, inst);
  if (n_results > 1) ek_wgsl_fail(w, "functions with several results are not in the WGSL target yet");
  if (skd_string_length(w->fn_names[function_id]) == 0) {
    SKDBufferStream buffer;
    SKDStream *named = skd_acquire_scratch_stream(w->base.ctx, &buffer);
    skd_fmt(named, "f{}_", (SKDUint64)function_id);
    ek_wgsl_identifier(named, callee->symbol.name);
    SKDString text;
    skd_buffer_stream_result(&buffer, &text);
    skd_slice_clone(w->base.ctx, &w->fn_names[function_id], &w->text->allocator, text);
    skd_release_scratch_stream(w->base.ctx, &buffer);
    skd_vec_push(w->base.ctx, w->worklist, function_id);
  }
  if (n_results == 1) ek_wgsl_declare(w, stream, frame, result, false, true);
  else skd_stream_print_repeat(stream, '\t', frame->depth);
  skd_fmt(stream, "{}(", w->fn_names[function_id]);
  for skd_slice_enumerate(i, params) {
    if (i) skd_stream_print(stream, SKD_STRING(", "));
    if (skd_slice_load(params, i)->kind != SKD_TYPE_KIND_REFERENCE) {
      ek_wgsl_operand(w, stream, inst, i + 1);
      continue;
    }
    // A reference: a pointer to a function variable (WGSL passes no pointers to buffers or private variables here).
    SKDIRValue ref = skd_slice_load(operands, i + 1);
    u32 kind = 0;
    ek_wgsl_base_global(w, ref, &kind);
    if (kind != EK_WGSL_BASE_LOCAL) {
      ek_wgsl_fail(w, "'{}' takes a reference to a buffer or global and wasn't inlined: WGSL can't pass one", callee->symbol.name);
    }
    skd_stream_print_char(stream, '&');
    ek_wgsl_reference(w, stream, ref);
  }
  skd_stream_print(stream, SKD_STRING(");\n"));
}

static void ek_wgsl_mark_written(ek_wgsl_t *w, SKDIRValue ref) {
  u32 kind = 0, global = ek_wgsl_base_global(w, ref, &kind);
  if (kind == EK_WGSL_BASE_GLOBAL && skd_slice_load(w->base.module->globals, global)->storage == SKD_IR_STORAGE_BOUND) {
    ek_wgsl_bound(w, global)->written = true;
  }
}

static void ek_wgsl_statement(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRBlock *block,
                              SKDLength index) {
  const SKDIRInst *inst = skd_slice_addr(block->insts, index)->inst;
  SKDIRValues operands = skd_ir_operands(inst);
  SKDIRValue result = skd_ir_result(inst);
  SKDIROpcode opcode = skd_ir_opcode(inst);
  switch (opcode) {
  // References and texture-sampler pairs are written where they are used.
  case SKD_IR_NOP: case SKD_IR_GLOBAL: case SKD_IR_ACCESS: case SKD_IR_PHI: case SKD_IR_SAMPLED: break;
  case SKD_IR_UNDEF: case SKD_IR_ALLOCA: ek_wgsl_declare(w, stream, frame, result, true, false); break;
  case SKD_IR_STORE:
    ek_wgsl_mark_written(w, skd_ir_index(inst, 0));
    skd_stream_print_repeat(stream, '\t', frame->depth);
    ek_wgsl_reference(w, stream, skd_ir_index(inst, 0));
    skd_stream_print(stream, SKD_STRING(" = "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING(";\n"));
    break;
  case SKD_IR_CALL: ek_wgsl_call(w, stream, frame, inst); break;
  case SKD_IR_INSERT: {
    SKDLength last = skd_slice_length(operands) - 1;
    ek_wgsl_index_t at = { skd_ir_is_literal_at(inst, last), skd_ir_index(inst, last) };
    ek_wgsl_declare(w, stream, frame, result, true, true);
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(";\n"));
    ek_wgsl_line(stream, frame, "r{}", (SKDUint64)result);
    ek_wgsl_member(w, stream, ek_wgsl_type_of(w, result), at);
    skd_stream_print(stream, SKD_STRING(" = "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING(";\n"));
    break;
  }
  case SKD_IR_IF: ek_wgsl_if(w, stream, frame, block, index); break;
  case SKD_IR_LOOP: ek_wgsl_loop(w, stream, frame, block, index); break;
  case SKD_IR_YIELD: ek_wgsl_assign_phis(w, stream, frame, &frame->joins, frame->arm); break;
  case SKD_IR_BR: break;
  case SKD_IR_BREAK:
    ek_wgsl_assign_phis(w, stream, frame, &frame->exits, skd_ir_index(inst, 0));
    ek_wgsl_line(stream, frame, "break;\n");
    break;
  case SKD_IR_CONTINUE:
    ek_wgsl_continue(w, stream, frame, skd_ir_index(inst, 0) + 1);
    ek_wgsl_line(stream, frame, "continue;\n");
    break;
  case SKD_IR_RETURN: ek_wgsl_return(w, stream, frame, inst); break;
  case SKD_IR_KILL: case SKD_IR_DEMOTE: ek_wgsl_line(stream, frame, "discard;\n"); break;
  case SKD_IR_IMULE: case SKD_IR_UMULE: {
    // low, high = a * b in 64 bits (divisions by constants become these): WGSL has none, so helpers.
    if (ek_wgsl_type_of(w, result)->kind != SKD_TYPE_KIND_SCALAR) ek_wgsl_fail(w, "wide multiplies of vectors are not in the WGSL target yet");
    w->mule = true;
    ek_wgsl_line(stream, frame, "let r{}_m = {}(", (SKDUint64)result, opcode == SKD_IR_IMULE ? SKD_STRING("ek_imule") : SKD_STRING("ek_umule"));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(", "));
    ek_wgsl_operand(w, stream, inst, 1);
    skd_stream_print(stream, SKD_STRING(");\n"));
    ek_wgsl_declare(w, stream, frame, result, false, true);
    skd_fmt(stream, "r{}_m.x;\n", (SKDUint64)result);
    ek_wgsl_declare(w, stream, frame, result + 1, false, true);
    skd_fmt(stream, "r{}_m.y;\n", (SKDUint64)result);
    break;
  }
  case SKD_IR_FMODF: case SKD_IR_FFREXP: {
    // f, i = modf x: WGSL returns both in a struct.
    bool modf = opcode == SKD_IR_FMODF;
    ek_wgsl_line(stream, frame, "let r{}_p = {}(", (SKDUint64)result, modf ? SKD_STRING("modf") : SKD_STRING("frexp"));
    ek_wgsl_operand(w, stream, inst, 0);
    skd_stream_print(stream, SKD_STRING(");\n"));
    ek_wgsl_declare(w, stream, frame, result, false, true);
    skd_fmt(stream, "r{}_p.fract;\n", (SKDUint64)result);
    ek_wgsl_declare(w, stream, frame, result + 1, false, true);
    skd_fmt(stream, "r{}_p.{};\n", (SKDUint64)result, modf ? SKD_STRING("whole") : SKD_STRING("exp"));
    break;
  }
  case SKD_IR_BARRIER: case SKD_IR_FENCE: {
    bool control = opcode == SKD_IR_BARRIER;
    u32 execution = skd_ir_index(inst, 0);
    if (!control || execution != SKD_IR_SCOPE_WORKGROUP) ek_wgsl_fail(w, "WGSL has workgroup barriers only");
    ek_wgsl_line(stream, frame, "workgroupBarrier();\n");
    break;
  }
  default:
    if (skd_ir_is_atomic(opcode)) {
      ek_wgsl_fail(w, "atomics are not in the WGSL target yet (WGSL keeps them in atomic<T> types)");
    } else if (SKD_IR_OPCODES[opcode].effect & SKD_IR_EFFECT_CONVERGENT && !(SKD_IR_OPCODES[opcode].effect & SKD_IR_EFFECT_DERIVATIVE)) {
      ek_wgsl_fail(w, "subgroup operations are not in the WGSL target yet");
    } else if (!result) {
      ek_wgsl_fail(w, "the WGSL target does not have '{}' yet", SKD_IR_OPCODES[opcode].name);
    } else {
      const SKDType *type = ek_wgsl_type_of(w, result);
      bool mutable = type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_MATRIX;
      ek_wgsl_declare(w, stream, frame, result, mutable, true);
      ek_wgsl_expression(w, stream, inst);
      skd_stream_print(stream, SKD_STRING(";\n"));
    }
  }
}

static void ek_wgsl_block(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame, const SKDIRBlock *block) {
  for (; block; block = skd_ir_next(frame->function, block)) {
    for skd_slice_enumerate(i, block->insts) ek_wgsl_statement(w, stream, frame, block, i);
  }
}

static void ek_wgsl_body(ek_wgsl_t *w, SKDStream *stream, const ek_wgsl_frame_t *frame) {
  w->base.function = frame->function;
  ek_wgsl_block(w, stream, frame, skd_ir_body(frame->function));
}

// Entry points.

typedef struct {
  const char *name; // WGSL's builtin
  const char *type; // its type in WGSL
} ek_wgsl_builtin_t;

static ek_wgsl_builtin_t ek_wgsl_context_builtin(u32 context) {
  switch (context) {
  case SKD_IR_CONTEXT_VERTEXID: return (ek_wgsl_builtin_t){ "vertex_index", "u32" };
  case SKD_IR_CONTEXT_INSTANCEID: return (ek_wgsl_builtin_t){ "instance_index", "u32" };
  case SKD_IR_CONTEXT_FRAGCOORD: return (ek_wgsl_builtin_t){ "position", "vec4<f32>" };
  case SKD_IR_CONTEXT_FRONTFACING: return (ek_wgsl_builtin_t){ "front_facing", "bool" };
  case SKD_IR_CONTEXT_SAMPLEID: return (ek_wgsl_builtin_t){ "sample_index", "u32" };
  case SKD_IR_CONTEXT_SAMPLEMASK: return (ek_wgsl_builtin_t){ "sample_mask", "u32" };
  case SKD_IR_CONTEXT_DISPATCHTHREADID: return (ek_wgsl_builtin_t){ "global_invocation_id", "vec3<u32>" };
  case SKD_IR_CONTEXT_WORKGROUPTHREADID: return (ek_wgsl_builtin_t){ "local_invocation_id", "vec3<u32>" };
  case SKD_IR_CONTEXT_WORKGROUPTHREADINDEX: return (ek_wgsl_builtin_t){ "local_invocation_index", "u32" };
  case SKD_IR_CONTEXT_WORKGROUPID: return (ek_wgsl_builtin_t){ "workgroup_id", "vec3<u32>" };
  case SKD_IR_CONTEXT_WORKGROUPCOUNT: return (ek_wgsl_builtin_t){ "num_workgroups", "vec3<u32>" };
  default: return (ek_wgsl_builtin_t){ "", "" };
  }
}

static const char *ek_wgsl_output_builtin(u32 builtin) {
  switch (builtin) {
  case SKD_IR_BUILTIN_POSITION: return "position";
  case SKD_IR_BUILTIN_DEPTH: return "frag_depth";
  case SKD_IR_BUILTIN_SAMPLEMASK: return "sample_mask";
  default: return "";
  }
}

static void ek_wgsl_interpolation(ek_wgsl_t *w, SKDStream *stream, SKDIRBinding binding, const SKDType *type) {
  bool integer = skd_type_scalar_of(type).kind != SKD_SCALAR_KIND_FLOAT;
  if (binding.interpolate == SKD_IR_INTERPOLATE_FLAT || integer) {
    skd_stream_print(stream, SKD_STRING("@interpolate(flat) "));
    return;
  }
  const char *kind = binding.interpolate == SKD_IR_INTERPOLATE_NO_PERSPECTIVE ? "linear" : "perspective";
  const char *sampling = binding.sampling == SKD_IR_SAMPLING_CENTROID ? ", centroid"
                         : binding.sampling == SKD_IR_SAMPLING_SAMPLE ? ", sample" : "";
  if (kind[0] == 'p' && !sampling[0]) return;
  skd_fmt(stream, "@interpolate({}{}) ", ek_wgsl_str(kind), ek_wgsl_str(sampling));
  (void)w;
}

static void ek_wgsl_entry(ek_wgsl_t *w, const SKDIRFunction *entry, u32 contexts) {
  SKDStream *out = w->bodies;
  SKDTypes params = skd_type_params(entry->symbol.type);
  const SKDType *result = skd_type_result(entry->symbol.type);
  SKDString name = entry->symbol.name;
  if (ek_wgsl_reserved(name) || skd_string_begins(name, SKD_STRING("__"))) {
    ek_wgsl_fail(w, "'{}' is a reserved word in WGSL: rename the entry point", name);
  }
  SKDIRBindings outputs = entry->outputs;
  // The output struct.
  if (skd_slice_length(outputs)) {
    skd_fmt(w->types, "struct ek_out_{} {{\n", name);
    for skd_slice_enumerate(i, outputs) {
      SKDIRBinding binding = skd_slice_load(outputs, i);
      const SKDType *field = skd_slice_load(result->parts, i);
      skd_stream_print_char(w->types, '\t');
      if (binding.kind == SKD_IR_BIND_BUILTIN) {
        const char *builtin = ek_wgsl_output_builtin(binding.number);
        if (!builtin[0]) ek_wgsl_fail(w, "WGSL has no output like '{}' of '{}'", skd_ir_builtin_row((SKDIRBuiltin)(binding.number))->name, name);
        skd_fmt(w->types, "@builtin({}) ", ek_wgsl_str(builtin));
      } else {
        if (binding.index != 0) ek_wgsl_fail(w, "dual-source blending is not in the WGSL target yet");
        skd_fmt(w->types, "@location({}) ", (SKDUint64)binding.number);
        if (entry->stage == SKD_IR_STAGE_VERTEX) ek_wgsl_interpolation(w, w->types, binding, field);
      }
      ek_wgsl_field(w->types, result, i);
      skd_stream_print(w->types, SKD_STRING(": "));
      ek_wgsl_type(w, w->types, field);
      skd_stream_print(w->types, SKD_STRING(",\n"));
    }
    skd_stream_print(w->types, SKD_STRING("}\n\n"));
  }
  // The function.
  skd_stream_print_char(out, '\n');
  if (entry->stage == SKD_IR_STAGE_VERTEX) skd_stream_print(out, SKD_STRING("@vertex\n"));
  else if (entry->stage == SKD_IR_STAGE_FRAGMENT) skd_stream_print(out, SKD_STRING("@fragment\n"));
  else if (entry->stage == SKD_IR_STAGE_COMPUTE) {
    skd_fmt(out, "@compute @workgroup_size({}, {}, {})\n", (SKDUint64)entry->workgroup[0], (SKDUint64)entry->workgroup[1],
            (SKDUint64)entry->workgroup[2]);
  } else {
    ek_wgsl_fail(w, "WGSL has vertex, fragment and compute shaders only");
  }
  skd_fmt(out, "fn {}(", name);
  u32 n_params = 0;
  for skd_slice_enumerate(i, params) { // as the SPIR-V generator reads them: one binding per parameter
    SKDIRBinding binding = skd_slice_load(entry->inputs, i);
    const SKDType *type = skd_slice_load(params, i);
    if (binding.kind != SKD_IR_BIND_ATTRIBUTE && binding.kind != SKD_IR_BIND_LOCATION) {
      ek_wgsl_fail(w, "input {} of '{}' (binding kind {}, number {}) is not in the WGSL target yet", (SKDUint64)i, name, (SKDUint64)binding.kind, (SKDUint64)binding.number);
    }
    if (n_params++) skd_stream_print(out, SKD_STRING(", "));
    skd_fmt(out, "@location({}) ", (SKDUint64)binding.number);
    if (binding.kind == SKD_IR_BIND_LOCATION) ek_wgsl_interpolation(w, out, binding, type);
    skd_fmt(out, "ek_in_{}: ", (SKDUint64)i);
    ek_wgsl_type(w, out, type);
  }
  for (u32 c = 0; c < EK_WGSL_MAX_CONTEXTS; c++) {
    if (!(contexts >> c & 1)) continue;
    ek_wgsl_builtin_t builtin = ek_wgsl_context_builtin(c);
    if (n_params++) skd_stream_print(out, SKD_STRING(", "));
    skd_fmt(out, "@builtin({}) ek_b_{}: {}", ek_wgsl_str(builtin.name), skd_ir_context_row((SKDIRContext)(c))->name, ek_wgsl_str(builtin.type));
  }
  skd_stream_print_char(out, ')');
  if (skd_slice_length(outputs)) skd_fmt(out, " -> ek_out_{}", name);
  skd_stream_print(out, SKD_STRING(" {\n"));
  for (u32 c = 0; c < EK_WGSL_MAX_CONTEXTS; c++) {
    if (!(contexts >> c & 1)) continue;
    skd_fmt(out, "\tek_ctx_{} = ", skd_ir_context_row((SKDIRContext)(c))->name);
    ek_wgsl_type(w, out, w->contexts[c]);
    skd_fmt(out, "(ek_b_{});\n", skd_ir_context_row((SKDIRContext)(c))->name);
  }
  ek_wgsl_frame_t frame = { entry, SKD_NULLPTR, { SKD_NULLPTR, 0 }, { SKD_NULLPTR, 0 }, 0, 1, true };
  w->base.function = entry;
  for skd_slice_enumerate(i, entry->args) {
    ek_wgsl_declare(w, out, &frame, skd_slice_load(entry->args, i), false, true);
    skd_fmt(out, "ek_in_{};\n", (SKDUint64)i);
  }
  w->in_entry = true;
  ek_wgsl_body(w, out, &frame);
  w->in_entry = false;
  skd_stream_print(out, SKD_STRING("}\n"));
}

static void ek_wgsl_functions(ek_wgsl_t *w) {
  SKDStream *out = w->bodies;
  // Writing a body can add callees to the list.
  for (SKDLength i = 0; i < skd_vec_length(w->worklist); i++) {
    u32 function_id = w->worklist[i];
    const SKDIRFunction *fn = skd_slice_load(w->base.module->functions, function_id);
    const SKDType *result = skd_type_result(fn->symbol.type);
    SKDTypes params = skd_type_params(fn->symbol.type);
    ek_wgsl_frame_t frame = { fn, SKD_NULLPTR, { SKD_NULLPTR, 0 }, { SKD_NULLPTR, 0 }, 0, 1, false };
    skd_fmt(out, "\nfn {}(", w->fn_names[function_id]);
    for skd_slice_enumerate(p, params) {
      const SKDType *param = skd_slice_load(params, p);
      if (p) skd_stream_print(out, SKD_STRING(", "));
      skd_fmt(out, "r{}: ", (SKDUint64)skd_slice_load(fn->args, p));
      if (param->kind == SKD_TYPE_KIND_REFERENCE) {
        skd_stream_print(out, SKD_STRING("ptr<function, "));
        ek_wgsl_type(w, out, skd_type_nonref(param));
        skd_stream_print_char(out, '>');
      } else {
        ek_wgsl_type(w, out, param);
      }
    }
    skd_stream_print_char(out, ')');
    bool returns_value = result->kind != SKD_TYPE_KIND_TUPLE;
    if (result->kind == SKD_TYPE_KIND_TUPLE && skd_slice_length(result->parts) != 0) {
      ek_wgsl_fail(w, "functions with several results are not in the WGSL target yet");
    }
    if (returns_value) {
      skd_stream_print(out, SKD_STRING(" -> "));
      ek_wgsl_type(w, out, result);
    }
    skd_stream_print(out, SKD_STRING(" {\n"));
    ek_wgsl_body(w, out, &frame);
    const SKDIRSummary *summary = skd_ir_summary(w->base.module, fn, w->base.ctx);
    if (returns_value && (summary->flags & SKD_IR_SUMMARY_RETURNS) == 0) {
      skd_stream_print(out, SKD_STRING("\tvar r0: "));
      ek_wgsl_type(w, out, result);
      skd_stream_print(out, SKD_STRING(";\n\treturn r0;\n"));
    }
    skd_stream_print(out, SKD_STRING("}\n"));
  }
}

// The walk before writing: types named, contexts and comparisons found.

static void ek_wgsl_enter(void *udata, const SKDIRFunction *fn) {
  ek_wgsl_t *w = (ek_wgsl_t *)udata;
  ek_wgsl_name_type(w, fn->symbol.type);
}

static void ek_wgsl_visit(void *udata, SKDIRInst *inst) {
  ek_wgsl_t *w = (ek_wgsl_t *)udata;
  SKDIRValue result = skd_ir_result(inst);
  u32 count = skd_ir_result_count(w->base.module, w->base.function, inst);
  for (u32 i = 0; i < count; i++) ek_wgsl_name_type(w, skd_slice_addr(w->base.function->values, result + i)->type);
  SKDIROpcode opcode = skd_ir_opcode(inst);
  if (opcode == SKD_IR_INPUT) {
    u32 context = skd_ir_index(inst, 0);
    if (context >= EK_WGSL_MAX_CONTEXTS || !ek_wgsl_context_builtin(context).name[0]) {
      ek_wgsl_fail(w, "WGSL has no input like '{}'", skd_ir_context_row((SKDIRContext)(context < EK_WGSL_MAX_CONTEXTS ? context : 0))->name);
      return;
    }
    w->contexts[context] = ek_wgsl_type_of(w, result);
    w->entry_contexts |= 1u << context;
  } else if (opcode == SKD_IR_GLOBAL) {
    u32 global_id = skd_ir_index(inst, 0);
    const SKDIRGlobal *global = skd_slice_load(w->base.module->globals, global_id);
    ek_wgsl_name_type(w, global->symbol.type);
    w->used[global_id] = 1;
    if (global->storage == SKD_IR_STORAGE_BOUND) {
      if (global->binding.kind == SKD_IR_BIND_IMMEDIATE) ek_wgsl_fail(w, "WebGPU has no immediates (push constants)");
      if (global->binding.kind == SKD_IR_BIND_HEAP) ek_wgsl_fail(w, "WebGPU has no bindless heap (the web uses Ek.Bindless=false)");
      ek_wgsl_bound(w, global_id);
    }
  } else if (skd_ir_dense(opcode) == SKD_IR_SAMPLE || skd_ir_dense(opcode) == SKD_IR_SAMPLELOD ||
             skd_ir_dense(opcode) == SKD_IR_GATHER || skd_ir_uncompared(skd_ir_dense(opcode)) != skd_ir_dense(opcode)) {
    const SKDIRInst *def = skd_ir_value_def(w->base.function, skd_ir_index(inst, 0));
    if (!def || skd_ir_opcode(def) != SKD_IR_SAMPLED) return;
    const SKDIRInst *tex = skd_ir_value_def(w->base.function, skd_ir_index(def, 0));
    const SKDIRInst *smp = skd_ir_value_def(w->base.function, skd_ir_index(def, 1));
    if (!tex || !smp || skd_ir_opcode(tex) != SKD_IR_GLOBAL || skd_ir_opcode(smp) != SKD_IR_GLOBAL) return;
    bool compared = skd_ir_uncompared(skd_ir_dense(opcode)) != skd_ir_dense(opcode);
    ek_wgsl_bound_t *t = ek_wgsl_bound(w, skd_ir_index(tex, 0));
    ek_wgsl_bound_t *s = ek_wgsl_bound(w, skd_ir_index(smp, 0));
    if (compared) t->compared = s->compared = true;
    else t->sampled = true;
  }
}

static void ek_wgsl_declare_bound(ek_wgsl_t *w) {
  SKDStream *out = w->globals;
  for (SKDLength n = skd_vec_length(w->bound), i = 0; i < n; i++) {
    const ek_wgsl_bound_t *b = &w->bound[i];
    const SKDIRGlobal *g = skd_slice_load(w->base.module->globals, b->global);
    SKDIRBind kind = (SKDIRBind)g->binding.kind;
    skd_fmt(out, "@group({}) @binding({}) ", b->key >> 32, b->key & 0xffffffffu);
    if (kind == SKD_IR_BIND_CONSTANT) {
      skd_stream_print(out, SKD_STRING("var<uniform> "));
      ek_wgsl_check_strides(w, g->symbol.type);
    } else if (kind == SKD_IR_BIND_STORAGE) {
      // ek's group 0 (ek_gpu.h): in a compute module the bound buffers (bindings 5 to 8) are WebGPU 'storage'
      // bindings, which take read_write variables only, whether this module writes them or not. (A compute shader
      // writing bindings 1 to 4 compiles, but ek's pipelines see those read-only.)
      bool bound_buffer = w->compute && (b->key >> 32) == 0 && (b->key & 0xffffffffu) >= 5 && (b->key & 0xffffffffu) <= 8;
      skd_stream_print(out, b->written || bound_buffer ? SKD_STRING("var<storage, read_write> ") : SKD_STRING("var<storage, read> "));
      ek_wgsl_check_strides(w, g->symbol.type);
    } else {
      skd_stream_print(out, SKD_STRING("var "));
    }
    ek_wgsl_bound_name(w, out, b->global);
    skd_stream_print(out, SKD_STRING(": "));
    if (kind == SKD_IR_BIND_TEXTURE || kind == SKD_IR_BIND_IMAGE) {
      if (b->compared && b->sampled) {
        ek_wgsl_fail(w, "texture {} is sampled with and without a comparison: WGSL's depth textures only compare", b->key & 0xffffffffu);
      }
      ek_wgsl_texture_type(w, out, g->symbol.type, b->compared);
    } else if (kind == SKD_IR_BIND_SAMPLER) {
      skd_stream_print(out, b->compared ? SKD_STRING("sampler_comparison") : SKD_STRING("sampler"));
    } else {
      ek_wgsl_type(w, out, g->symbol.type);
    }
    skd_stream_print(out, SKD_STRING(";\n"));
  }
}

static void ek_wgsl_declare_globals(ek_wgsl_t *w) {
  SKDStream *out = w->globals;
  // Constant and workgroup globals reached from an entry: every non-bound global named ek_gN is declared once.
  SKDIRGlobals globals = w->base.module->globals;
  for skd_slice_enumerate(i, globals) {
    const SKDIRGlobal *g = skd_slice_load(globals, i);
    if (g->storage == SKD_IR_STORAGE_BOUND || skd_type_is_feature(g->symbol.type)) continue;
    if (!w->used[i]) continue;
    if (g->storage == SKD_IR_STORAGE_WORKGROUP) {
      skd_fmt(out, "var<workgroup> ek_g{}: ", (SKDUint64)i);
      ek_wgsl_type(w, out, g->symbol.type);
      skd_stream_print(out, SKD_STRING(";\n"));
    } else if (skd_slice_length(g->data)) {
      // Constant data, as a private variable (indexable at run time everywhere).
      SKDBufferStream buffer;
      SKDStream *value = skd_acquire_scratch_stream(w->base.ctx, &buffer);
      SKDLength offset = 0;
      // Literal values of the global's type, through the same writer as constructs.
      const SKDType *type = g->symbol.type;
      SKDLength cursor = 0;
      (void)cursor;
      ek_wgsl_type(w, value, type);
      skd_stream_print_char(value, '(');
      SKDLength count = 0;
      const SKDType *elem = SKD_NULLPTR;
      SKDType scalar_type;
      if (type->kind == SKD_TYPE_KIND_VECTOR || type->kind == SKD_TYPE_KIND_MATRIX) {
        SKDScalarType component = skd_type_scalar_of(type);
        scalar_type = skd_type_scalar(component.kind, component.bits);
        elem = &scalar_type;
        count = type->kind == SKD_TYPE_KIND_VECTOR ? skd_type_lanes(type) : (SKDLength)skd_type_cols(type) * skd_type_rows(type);
      } else if (type->kind == SKD_TYPE_KIND_ARRAY) {
        elem = skd_type_elem(type);
        count = skd_type_length(type);
      }
      if (elem && (elem->kind == SKD_TYPE_KIND_SCALAR || elem->kind == SKD_TYPE_KIND_ENUM)) {
        for (SKDLength k = 0; k < count; k++) {
          if (k) skd_stream_print(value, SKD_STRING(", "));
          ek_wgsl_literal(w, value, elem, skd_slice_load(g->data, offset++));
        }
      } else if (elem && elem->kind == SKD_TYPE_KIND_VECTOR) {
        SKDScalarType component = skd_type_scalar_of(elem);
        SKDType lane = skd_type_scalar(component.kind, component.bits);
        for (SKDLength k = 0; k < count; k++) {
          if (k) skd_stream_print(value, SKD_STRING(", "));
          ek_wgsl_type(w, value, elem);
          skd_stream_print_char(value, '(');
          for (u32 l = 0; l < skd_type_lanes(elem); l++) {
            if (l) skd_stream_print(value, SKD_STRING(", "));
            ek_wgsl_literal(w, value, &lane, skd_slice_load(g->data, offset++));
          }
          skd_stream_print_char(value, ')');
        }
      } else {
        ek_wgsl_fail(w, "constant tables of '{}' are not in the WGSL target yet", type);
      }
      skd_stream_print_char(value, ')');
      SKDString text;
      skd_buffer_stream_result(&buffer, &text);
      skd_fmt(out, "var<private> ek_g{}: ", (SKDUint64)i);
      ek_wgsl_type(w, out, type);
      skd_fmt(out, " = {};\n", text);
      skd_release_scratch_stream(w->base.ctx, &buffer);
    }
  }
  for (u32 c = 0; c < EK_WGSL_MAX_CONTEXTS; c++) {
    if (!w->contexts[c]) continue;
    skd_fmt(out, "var<private> ek_ctx_{}: ", skd_ir_context_row((SKDIRContext)(c))->name);
    ek_wgsl_type(w, out, w->contexts[c]);
    skd_stream_print(out, SKD_STRING(";\n"));
  }
}

static void ek_wgsl_execute(void *udata) {
  ek_wgsl_t *w = (ek_wgsl_t *)udata;
  SKDGenerator *base = &w->base;
  SKDContext *ctx = base->ctx;
  w->text = skd_acquire_scratch(ctx);
  w->indexes = skd_acquire_scratch_vec(ctx, ek_wgsl_index_t, 64);
  w->fn_names = skd_acquire_scratch_vec(ctx, SKDString, 16);
  w->worklist = skd_acquire_scratch_vec(ctx, SKDUint32, 16);
  w->type_names = skd_acquire_scratch_vec(ctx, SKDString, 16);
  w->types_named = skd_acquire_scratch_vec(ctx, const SKDType *, 16);
  w->bound = skd_acquire_scratch_vec(ctx, ek_wgsl_bound_t, 16);
  w->samples = skd_acquire_scratch_vec(ctx, SKDUint8, 16);
  w->used = skd_acquire_scratch_vec(ctx, SKDUint8, 16);
  SKDStream **streams[] = { &w->types, &w->globals, &w->bodies };
  for (u32 i = 0; i < 3; i++) *streams[i] = skd_acquire_scratch_stream(ctx, &w->buffers[i]);
  w->counts = skd_ir_bind_counts(base->module);
  skd_vec_resize(ctx, w->fn_names, skd_slice_length(base->module->functions));
  skd_vec_resize(ctx, w->samples, skd_slice_length(base->module->globals));
  skd_vec_resize(ctx, w->used, skd_slice_length(base->module->globals));

  // Every entry point: walked (types, resources, contexts), then written.
  const SKDIRFunction *entries[EK_SHADERC_MAX_ENTRIES];
  u32 contexts[EK_SHADERC_MAX_ENTRIES];
  u32 n_entries = 0;
  for skd_slice_each(SKDIRFunction *const, elem, base->module->functions) {
    const SKDIRFunction *fn = *elem;
    if (fn->stage == SKD_IR_STAGE_NONE || !skd_ir_body(fn) || n_entries == EK_SHADERC_MAX_ENTRIES) continue;
    base->entry = fn;
    w->entry_contexts = 0;
    skd_gen_walk(base, w->samples, ek_wgsl_enter, ek_wgsl_visit, w);
    entries[n_entries] = fn;
    contexts[n_entries++] = w->entry_contexts;
    if (fn->stage == SKD_IR_STAGE_COMPUTE) w->compute = true;
  }
  if (n_entries == 0) ek_wgsl_fail(w, "there is no entry point to generate WGSL for");
  for (u32 i = 0; i < n_entries; i++) {
    base->entry = entries[i];
    ek_wgsl_entry(w, entries[i], contexts[i]);
  }
  ek_wgsl_functions(w);
  ek_wgsl_declare_bound(w);
  ek_wgsl_declare_globals(w);

  SKDStream *out = base->stream;
  skd_stream_print(out, SKD_STRING("// Made by ek_shaderc --target wgsl from Shokado's IR.\n"));
  skd_stream_print(out, SKD_STRING("diagnostic(off, derivative_uniformity);\n\n"));
  if (w->nonfinite) skd_stream_print(out, SKD_STRING("fn ek_f32_bits(b: u32) -> f32 { return bitcast<f32>(b); }\n\n"));
  if (w->mule) {
    skd_stream_print(out, SKD_STRING(
      "// a * b in 64 bits: (low, high), from 16-bit halves.\n"
      "fn ek_umule(a: u32, b: u32) -> vec2<u32> {\n"
      "\tlet p00 = (a & 0xffffu) * (b & 0xffffu);\n"
      "\tlet p01 = (a & 0xffffu) * (b >> 16u);\n"
      "\tlet p10 = (a >> 16u) * (b & 0xffffu);\n"
      "\tlet p11 = (a >> 16u) * (b >> 16u);\n"
      "\tlet mid = (p00 >> 16u) + (p01 & 0xffffu) + (p10 & 0xffffu);\n"
      "\treturn vec2<u32>(a * b, p11 + (p01 >> 16u) + (p10 >> 16u) + (mid >> 16u));\n"
      "}\n\n"
      "fn ek_imule(a: i32, b: i32) -> vec2<i32> {\n"
      "\tlet u = ek_umule(bitcast<u32>(a), bitcast<u32>(b));\n"
      "\tlet high = u.y - select(0u, bitcast<u32>(b), a < 0i) - select(0u, bitcast<u32>(a), b < 0i);\n"
      "\treturn vec2<i32>(bitcast<i32>(u.x), bitcast<i32>(high));\n"
      "}\n\n"));
  }
  for (u32 i = 0; i < 3; i++) {
    SKDString text;
    skd_buffer_stream_result(&w->buffers[i], &text);
    skd_stream_print(out, text);
    if (i == 1 && skd_string_length(text)) skd_stream_print_char(out, '\n');
  }

  for (u32 i = 3; i-- > 0;) skd_release_scratch_stream(ctx, &w->buffers[i]);
  skd_release_scratch_vec(ctx, w->used);
  skd_release_scratch_vec(ctx, w->samples);
  skd_release_scratch_vec(ctx, w->bound);
  skd_release_scratch_vec(ctx, w->types_named);
  skd_release_scratch_vec(ctx, w->type_names);
  skd_release_scratch_vec(ctx, w->worklist);
  skd_release_scratch_vec(ctx, w->fn_names);
  skd_release_scratch_vec(ctx, w->indexes);
  skd_release_scratch(ctx, w->text);
}

// The module lowered as for SPIR-V (and optimized again by that), then written as one WGSL module.
static SKDStatus ek_wgsl_generate(SKDIRModule *module, const SKDGenOptions *options, SKDStream *stream,
                                  SKDContext *ctx) {
  SKDStatus status = skd_gen_lower(SKD_STRING("SPIRV"), module, options, ctx);
  if (status != SKD_STATUS_OK) return status;
  ek_wgsl_t w;
  SKDGenerator base = { module, options, stream, ctx, SKD_NULLPTR, SKD_NULLPTR };
  status = skd_gen_execute(&w.base, sizeof w, base, ek_wgsl_execute);
  if (status != SKD_STATUS_OK) return status;
  return skd_stream_status(stream);
}
