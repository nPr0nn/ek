// The shader compiler for .bento shaders (Bento, Shokado's language): SPIR-V for Vulkan 1.3. The builder compiles
// it for the machine it runs on, like the cooker, and runs it on the .bento files beside the .slang ones; by hand:
//
//   out/tools/ek_shaderc in.bento -o out.spv [--std std.bento] [-I dir]... [--feature=NAME.FIELD=VALUE]...
//                        [--target spirv|wgsl|glsl|bto]
//
// --target glsl (OpenGL's: no separate samplers) or bto (Bento back from the optimized IR) writes text, to read what
// Shokado made of a shader; the engine loads neither.
//
// --feature gives a feature's field a value (true/false, a number, an enum's .name): `const if` on it picks a
// variant at compile time, as -D does for Slang. A feature from an imported module goes by its qualified name (the
// engine's: --feature=ek_shared::Ek.Bindless=true). Every field of a feature named must be given.
//
// `import std;` compiles the vendored std.bento (or --std's) in this process; `import name;` compiles name.bento
// from the input's folder or a -I folder. Shokado writes one entry point per SPIR-V module: a file with one entry
// point becomes plain SPIR-V, one with several a shader pack (ek/gpu/ek_gpu_pack.h): each
// entry's SPIR-V under its Bento name, so the engine loads one file and asks for entries by name as it does with
// Slang's SPIR-V.
//
// A program of its own: Shokado (ek/_vendors/shokado, MIT) links only here, never into games.
#define EK_BASE_ONLY
#define EK_CORE_ONLY
#include "ek_engine.c"
#include "gpu/ek_gpu_pack.h"

// Shokado and Bento as one unity build, with the C-library glue of their own tools (stdio, files, diagnostics).
#include "shokado/src/lib/shokado/skd_arena.c"
#include "shokado/src/lib/shokado/skd_common.c"
#include "shokado/src/lib/shokado/skd_const.c"
#include "shokado/src/lib/shokado/skd_context.c"
#include "shokado/src/lib/shokado/skd_eval.c"
#include "shokado/src/lib/shokado/skd_except.c"
#include "shokado/src/lib/shokado/skd_fmt.c"
#include "shokado/src/lib/shokado/skd_gen.c"
#include "shokado/src/lib/shokado/skd_gen_air.c"
#include "shokado/src/lib/shokado/skd_gen_bto.c"
#include "shokado/src/lib/shokado/skd_gen_dxil.c"
#include "shokado/src/lib/shokado/skd_gen_glsl.c"
#include "shokado/src/lib/shokado/skd_gen_llvmbc.c"
#include "shokado/src/lib/shokado/skd_gen_spirv.c"
#include "shokado/src/lib/shokado/skd_gen_vm.c"
#include "shokado/src/lib/shokado/skd_hash.c"
#include "shokado/src/lib/shokado/skd_ir.c"
#include "shokado/src/lib/shokado/skd_ir_clone.c"
#include "shokado/src/lib/shokado/skd_ir_eval.c"
#include "shokado/src/lib/shokado/skd_ir_image.c"
#include "shokado/src/lib/shokado/skd_ir_instance.c"
#include "shokado/src/lib/shokado/skd_ir_pass.c"
#include "shokado/src/lib/shokado/skd_ir_verify.c"
#include "shokado/src/lib/shokado/skd_link.c"
#include "shokado/src/lib/shokado/skd_lower_arith.c"
#include "shokado/src/lib/shokado/skd_lower_atomic.c"
#include "shokado/src/lib/shokado/skd_lower_columns.c"
#include "shokado/src/lib/shokado/skd_lower_cubes.c"
#include "shokado/src/lib/shokado/skd_lower_demote.c"
#include "shokado/src/lib/shokado/skd_lower_heaps.c"
#include "shokado/src/lib/shokado/skd_lower_inputs.c"
#include "shokado/src/lib/shokado/skd_lower_layers.c"
#include "shokado/src/lib/shokado/skd_lower_ranges.c"
#include "shokado/src/lib/shokado/skd_lower_simd.c"
#include "shokado/src/lib/shokado/skd_lower_spill.c"
#include "shokado/src/lib/shokado/skd_math.c"
#include "shokado/src/lib/shokado/skd_opt.c"
#include "shokado/src/lib/shokado/skd_opt_algebra.c"
#include "shokado/src/lib/shokado/skd_opt_bits.c"
#include "shokado/src/lib/shokado/skd_opt_cse.c"
#include "shokado/src/lib/shokado/skd_opt_dce.c"
#include "shokado/src/lib/shokado/skd_opt_fold.c"
#include "shokado/src/lib/shokado/skd_opt_ifconv.c"
#include "shokado/src/lib/shokado/skd_opt_inline.c"
#include "shokado/src/lib/shokado/skd_opt_loop.c"
#include "shokado/src/lib/shokado/skd_opt_mem.c"
#include "shokado/src/lib/shokado/skd_opt_mem2reg.c"
#include "shokado/src/lib/shokado/skd_opt_sroa.c"
#include "shokado/src/lib/shokado/skd_stream.c"
#include "shokado/src/lib/shokado/skd_system.c"
#include "shokado/src/lib/shokado/skd_table.c"
#include "shokado/src/lib/shokado/skd_type.c"
#include "shokado/src/lib/shokado/skd_vm.c"
#include "shokado/src/lib/shokado/skd_vm_loader.c"
#include "shokado/src/lib/bento/bto_affine.c"
#include "shokado/src/lib/bento/bto_build.c"
#include "shokado/src/lib/bento/bto_eval.c"
#include "shokado/src/lib/bento/bto_lex.c"
#include "shokado/src/lib/bento/bto_parse.c"
#include "shokado/src/lib/bento/bto_sema.c"
#include "shokado/src/bin/skd_host.c"

#define EK_SHADERC_MAX_MODULES 32u
#define EK_SHADERC_MAX_DIRS 16u
#define EK_SHADERC_MAX_ENTRIES EK_GPU_SHADER_PACK_MAX_ENTRIES
#define EK_SHADERC_MAX_FIELDS 16u

#include "ek_shaderc_wgsl.c"

typedef struct {
  SKDString feature, field, value; // --feature=FEATURE.FIELD=VALUE
} ek_shaderc_field_t;

typedef struct {
  Host host;
  BTOSemaOptions limits;
  SKDString std_path;
  SKDString dirs[EK_SHADERC_MAX_DIRS]; // where `import name;` looks for name.bento
  u32 dir_count;
  SKDIRModule modules[EK_SHADERC_MAX_MODULES]; // imported, in the order they were first needed
  const SKDIRModule *given[EK_SHADERC_MAX_MODULES];
  u32 module_count;
  u32 depth; // imports being compiled, to stop cycles
  ek_shaderc_field_t fields[EK_SHADERC_MAX_FIELDS];
  u32 field_count;
  SKDString target; // Shokado's target name: SPIRV (the default) or GLSL
  bool text;        // a text target: entries one after another, each under a comment naming it
} ek_shaderc_t;

static SKDStatus ek_shaderc_compile(ek_shaderc_t *s, SKDString path, SKDIRModule *module);

static bool ek_shaderc_exists(ek_shaderc_t *s, SKDString path) {
  SKDFile *file = SKD_NULLPTR;
  if (skd_file_open(&s->host.filesystem, path, SKD_FILE_MODE_READ, &file) != SKD_STATUS_OK) return false;
  skd_file_close(&s->host.filesystem, file);
  return true;
}

// An import by name, compiled once: std from std_path, the rest as name.bento along the folders.
static SKDStatus ek_shaderc_import(ek_shaderc_t *s, SKDString name, SKDDiagnostic at) {
  for (u32 i = 0; i < s->module_count; i++) {
    if (skd_string_equal(s->modules[i].name, name)) return SKD_STATUS_OK;
  }
  if (s->module_count == EK_SHADERC_MAX_MODULES || s->depth >= EK_SHADERC_MAX_MODULES) {
    skd_report(&s->host.context, at, "too many imports, or an import cycle, at '{}'", name);
    return SKD_STATUS_INVALID;
  }
  SKDString path = skd_string_make(SKD_NULLPTR, 0);
  SKDBufferStream found;
  skd_buffer_stream_init(&found, SKD_NULLPTR, &s->host.heap);
  if (skd_string_equal(name, SKD_STRING("std"))) {
    path = s->std_path;
  } else {
    for (u32 i = 0; i < s->dir_count && !skd_slice_data(path); i++) {
      skd_buffer_stream_reset(&found);
      skd_fmt(&found.stream, "{}/{}.bento", s->dirs[i], name);
      SKDString candidate;
      if (skd_buffer_stream_result(&found, &candidate) == SKD_STATUS_OK && ek_shaderc_exists(s, candidate)) path = candidate;
    }
  }
  SKDStatus status = SKD_STATUS_OK;
  if (!skd_slice_data(path)) {
    skd_report(&s->host.context, at, "can't find module '{}' as {}.bento beside the shader or in a -I folder", name, name);
    status = SKD_STATUS_NOT_FOUND;
  } else {
    // Compiled into a local first: its own imports take the next slots.
    SKDIRModule module;
    skd_ir_module_init(&module, &s->host.context);
    s->depth++;
    status = ek_shaderc_compile(s, path, &module);
    s->depth--;
    if (status == SKD_STATUS_OK && !skd_string_equal(module.name, name)) {
      skd_report(&s->host.context, at, "{} is module '{}', not '{}'", path, module.name, name);
      status = SKD_STATUS_INVALID;
    }
    if (status == SKD_STATUS_OK && s->module_count == EK_SHADERC_MAX_MODULES) {
      skd_report(&s->host.context, at, "too many imports at '{}'", name);
      status = SKD_STATUS_INVALID;
    }
    if (status == SKD_STATUS_OK) {
      // Moved through its image: an IR module points into itself, so it can't be copied as bytes.
      SKDIRModule *slot = &s->modules[s->module_count];
      skd_ir_module_init(slot, &s->host.context);
      status = bytecode_copy(slot, &module, &s->host.context);
      if (status == SKD_STATUS_OK) {
        s->given[s->module_count] = slot;
        s->module_count++;
      } else {
        skd_ir_module_fini(slot);
      }
    }
    skd_ir_module_fini(&module);
  }
  skd_buffer_stream_fini(&found);
  return status;
}

// A .bento file to a module, its imports first.
static SKDStatus ek_shaderc_compile(ek_shaderc_t *s, SKDString path, SKDIRModule *module) {
  SKDContext *ctx = &s->host.context;
  const SKDAllocator *heap = s->host.system.allocator;
  SKDString shown = s->host.file;
  s->host.file = host_display_name(path);
  SKDString source;
  SKDStatus status = skd_file_load(SKD_NULLPTR, &s->host.filesystem, path, heap, &source);
  if (status != SKD_STATUS_OK) {
    host_report(&s->host, s->host.file, status);
    s->host.file = shown;
    return status;
  }
  BTOAST ast;
  bto_ast_init(&ast, ctx);
  BTOParser parser;
  bto_parse_init(&parser, &ast);
  SKDStatus parsed = bto_parse(&parser, s->host.file, source, ctx);
  status = ast.root ? SKD_STATUS_OK : parsed;
  if (ast.root) {
    BTOASTNodes decls = bto_ast_children(ast.root);
    for skd_slice_each(BTOASTNode *const, elem, decls) {
      const BTOASTNode *decl = *elem;
      if (decl->kind != BTO_AST_IMPORT) continue;
      SKDDiagnostic at = bto_ast_diagnostic(&ast, SKD_STATUS_NOT_FOUND, decl->location[0]);
      SKDString file = s->host.file;
      status = ek_shaderc_import(s, bto_ast_ref(decl)->name, at);
      s->host.file = file;
      if (status != SKD_STATUS_OK) break;
    }
  }
  if (status == SKD_STATUS_OK) {
    SKDIRModules given = { s->given, s->module_count };
    status = bto_sema(&ast, given, module, &s->limits, ctx);
  }
  bto_ast_fini(&ast);
  skd_free(heap, (void *)skd_slice_data(source), skd_string_length(source), 1);
  s->host.file = shown;
  return parsed != SKD_STATUS_OK ? parsed : status;
}

// One entry point of the module for s->target, generated from a copy (generating lowers the module it is given).
// Fast math as Slang and GLSL compilers have it: contraction (a * b + c may become one fma; without it the SPIR-V
// target decorates every float op NoContraction), reassociation and other transforms (x / c becomes x * (1 / c):
// mesh.bento's lights divided by pi, 16% slower on NVIDIA at 4K with 96 lights), and no NaNs (min, max and clamp
// become FMin/FMax/FClamp, not the NaN-exact N forms). On every block, where the optimizer reads it.
#define EK_SHADERC_FAST (SKD_IR_FAST_NONANS | SKD_IR_FAST_TRANSFORMS)

static void ek_shaderc_fast_math(SKDIRModule *module) {
  for skd_slice_each(SKDIRFunction *const, fn, module->functions) {
    for skd_slice_each(SKDIRBlock *const, block, (*fn)->blocks) (*block)->fast |= (SKDUint8)EK_SHADERC_FAST;
  }
}

static SKDStatus ek_shaderc_gen(ek_shaderc_t *s, const SKDIRModule *built, SKDString entry, SKDBufferStream *out,
                                SKDString *bytes) {
  SKDContext *ctx = &s->host.context;
  SKDIRModule copy;
  skd_ir_module_init(&copy, ctx);
  SKDStatus status = bytecode_copy(&copy, built, ctx);
  if (status == SKD_STATUS_OK) {
    SKDGenOptions options = skd_gen_default_options();
    options.entry = entry;
    if (!s->text) options.environment = SKD_STRING("vulkan1.3");
    options.opt = SKD_OPT_ALL;
    ek_shaderc_fast_math(&copy);
    options.math_override = true; // the blocks lowering adds too
    options.math_flags = EK_SHADERC_FAST;
    // WGSL: every entry point in one module (entry is empty), written by ek_shaderc_wgsl.c.
    status = skd_string_equal(s->target, SKD_STRING("WGSL")) ? ek_wgsl_generate(&copy, &options, &out->stream, ctx)
                                                             : skd_gen(s->target, &copy, &options, &out->stream, ctx);
  }
  if (status == SKD_STATUS_OK) status = skd_buffer_stream_result(out, bytes);
  skd_ir_module_fini(&copy);
  return status;
}

// Features: the values of --feature, encoded as the feature's bytes and given to skd_ir_instantiate, after
// Shokado's own tool (src/bin/skd_llc.c).
static bool ek_shaderc_field_parse(SKDString text, ek_shaderc_field_t *field) {
  SKDLength equals = skd_string_index(text, '='); // the length when there is none
  if (equals >= skd_string_length(text)) return false;
  SKDString path = skd_string_slice(text, 0, equals);
  SKDLength dot = skd_string_index(path, '.');
  if (dot == 0 || dot >= skd_string_length(path)) return false;
  field->feature = skd_string_slice(path, 0, dot);
  field->field = skd_string_drop(path, dot + 1);
  field->value = skd_string_drop(text, equals + 1);
  return skd_string_length(field->field) != 0 && skd_string_length(field->value) != 0;
}

static bool ek_shaderc_value_parse(const SKDType *type, SKDString text, SKDUint64 *lane) {
  const SKDType *underlying = skd_type_underlying(type);
  bool real = skd_type_scalar_of(underlying).kind == SKD_SCALAR_KIND_FLOAT;
  bool negative = skd_string_length(text) && skd_string_at(text, 0) == '-';
  SKDString digits = skd_string_drop(text, negative);
  SKDUint64 magnitude = 0;
  if (type->kind == SKD_TYPE_KIND_ENUM) {
    SKDString name = skd_string_at(text, 0) == '.' ? skd_string_drop(text, 1) : text;
    SKDLength n_names = skd_type_name_count(type), id = 0;
    while (id < n_names && !skd_string_equal(skd_type_name(type, id), name)) id++;
    *lane = id < n_names ? (SKDUint64)skd_slice_addr(type->as.enumeration.enums, id)->value : 0;
    return id < n_names;
  }
  if (type->kind == SKD_TYPE_KIND_DOMAIN && real) {
    bool parsed = skd_const_parse(digits, SKD_CONST_RADIX_ANY, underlying, &magnitude);
    *lane = negative ? magnitude ^ 1ull << SKD_F32_SIGN : magnitude;
    return parsed;
  }
  if (type->kind == SKD_TYPE_KIND_DOMAIN) {
    bool parsed = skd_const_parse_integer(digits, SKD_CONST_RADIX_ANY, &magnitude);
    *lane = negative ? 0 - magnitude : magnitude;
    return parsed;
  }
  *lane = skd_string_equal(text, SKD_STRING("true"));
  return *lane || skd_string_equal(text, SKD_STRING("false"));
}

static const ek_shaderc_field_t *ek_shaderc_field_find(const ek_shaderc_t *s, SKDString feature, SKDString name) {
  for (u32 i = 0; i < s->field_count; i++) {
    if (skd_string_equal(s->fields[i].feature, feature) && skd_string_equal(s->fields[i].field, name)) return &s->fields[i];
  }
  return SKD_NULLPTR;
}

static const SKDType *ek_shaderc_feature_type(SKDIRModule *module, SKDContext *ctx, SKDString name) {
  SKDLength cursor = SKD_TABLE_START;
  SKDUint32 id = 0;
  while (skd_ir_find_symbol(module, ctx, name, SKD_IR_SYMBOL_GLOBAL, &cursor, &id)) {
    const SKDType *type = skd_slice_load(module->globals, id)->symbol.type;
    if (skd_type_is_feature(type)) return type;
  }
  return SKD_NULLPTR;
}

static bool ek_shaderc_feature_has(const SKDType *type, SKDString name) {
  for (SKDLength n = skd_slice_length(skd_type_params(type)), i = 0; i < n; i++) {
    if (skd_string_equal(type->as.structure.names[i], name)) return true;
  }
  return false;
}

static SKDStatus ek_shaderc_instantiate(ek_shaderc_t *s, SKDIRModule *module) {
  SKDContext *ctx = &s->host.context;
  const SKDDiagnostic diag = skd_diagnostic_bare(SKD_STATUS_INVALID);
  for (u32 i = 0; i < s->field_count; i++) {
    const ek_shaderc_field_t *f = &s->fields[i];
    const SKDType *type = ek_shaderc_feature_type(module, ctx, f->feature);
    if (!type) {
      skd_report(ctx, diag, "undeclared feature '{}'", f->feature);
      return SKD_STATUS_INVALID;
    }
    if (!ek_shaderc_feature_has(type, f->field)) {
      skd_report(ctx, diag, "'{}' has no field '{}'", f->feature, f->field);
      return SKD_STATUS_INVALID;
    }
    if (ek_shaderc_field_find(s, f->feature, f->field) != f) {
      skd_report(ctx, diag, "'{}.{}' is given twice", f->feature, f->field);
      return SKD_STATUS_INVALID;
    }
  }
  SKDArena *scratch = skd_acquire_scratch(ctx);
  SKDIRFeature features[EK_SHADERC_MAX_FIELDS];
  u32 count = 0;
  SKDStatus status = SKD_STATUS_OK;
  for (u32 i = 0; i < s->field_count && status == SKD_STATUS_OK; i++) {
    SKDString name = s->fields[i].feature;
    bool seen = false;
    for (u32 k = 0; k < i; k++) seen = seen || skd_string_equal(s->fields[k].feature, name);
    if (seen) continue;
    // The feature's bytes: every field given, stored as Shokado lays the struct out.
    const SKDType *type = ek_shaderc_feature_type(module, ctx, name);
    SKDTypes members = skd_type_params(type);
    SKDLength n = skd_slice_length(members), at = 0;
    SKDUint8 *bytes = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint8, type->size, true);
    SKDUint64 *lanes = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint64, n, true);
    if (!bytes || !lanes) {
      status = SKD_STATUS_OOM;
      break;
    }
    for (SKDLength m = 0; m < n && status == SKD_STATUS_OK; m++) {
      const SKDType *member = skd_slice_load(members, m);
      SKDString field = type->as.structure.names[m];
      const ek_shaderc_field_t *f = ek_shaderc_field_find(s, name, field);
      if (!f) {
        skd_report(ctx, diag, "'{}.{}' is not given (every field of a feature is)", name, field);
        status = SKD_STATUS_INVALID;
      } else if (!ek_shaderc_value_parse(member, f->value, &lanes[m])) {
        skd_report(ctx, diag, "expected a value of '{}' for '{}.{}' but found '{}'", member, name, field, f->value);
        status = SKD_STATUS_INVALID;
      }
    }
    if (status != SKD_STATUS_OK) break;
    skd_const_store(type, bytes, lanes, &at);
    features[count++] = (SKDIRFeature){ name, { bytes, type->size } };
  }
  if (status == SKD_STATUS_OK) {
    const SKDEvalOptions eval = skd_eval_default_options();
    status = skd_ir_instantiate(module, (SKDIRFeatures){ features, count }, &eval, ctx, skd_diagnostic_locate_none,
                                SKD_NULLPTR);
  }
  skd_release_scratch(ctx, scratch);
  return status;
}

static void ek_shaderc_put_u32(SKDStream *out, u32 v) {
  u8 b[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) };
  skd_stream_write(out, b, 4);
}

static int ek_shaderc_usage(void) {
  fputs("usage: ek_shaderc in.bento -o out.spv [--std std.bento] [-I dir]... [--feature=NAME.FIELD=VALUE]... [--target spirv|wgsl|glsl|bto]\n", stderr);
  return 2;
}

int main(int argc, char **argv) {
  ek_shaderc_t *s = calloc(1, sizeof *s); // big (the import modules): not on the stack
  if (!s) return 1;
  host_init(&s->host);
  s->limits = bto_sema_default_options();
  s->std_path = SKD_STRING("ek/_vendors/shokado/std/std.bento");
  s->target = SKD_STRING("SPIRV");
  SKDString input = skd_string_make(SKD_NULLPTR, 0), output = input;
  bool bad = false;
  for (int i = 1; i < argc && !bad; i++) {
    SKDString arg = host_string(argv[i]);
    bool has_value = i + 1 < argc;
    if (skd_string_equal(arg, SKD_STRING("-o")) && has_value) output = host_string(argv[++i]);
    else if (skd_string_equal(arg, SKD_STRING("--std")) && has_value) s->std_path = host_string(argv[++i]);
    else if (skd_string_equal(arg, SKD_STRING("-I")) && has_value && s->dir_count + 1u < EK_SHADERC_MAX_DIRS) s->dirs[1u + s->dir_count++] = host_string(argv[++i]);
    else if (skd_string_equal(arg, SKD_STRING("--target")) && has_value) {
      SKDString t = host_string(argv[++i]);
      s->text = !skd_string_equal(t, SKD_STRING("spirv"));
      if (skd_string_equal(t, SKD_STRING("spirv"))) s->target = SKD_STRING("SPIRV");
      else if (skd_string_equal(t, SKD_STRING("glsl"))) s->target = SKD_STRING("GLSL");
      else if (skd_string_equal(t, SKD_STRING("bto"))) s->target = SKD_STRING("BTO");
      else if (skd_string_equal(t, SKD_STRING("wgsl"))) s->target = SKD_STRING("WGSL");
      else bad = true;
    }
    else if (skd_string_begins(arg, SKD_STRING("--feature="))) {
      if (s->field_count == EK_SHADERC_MAX_FIELDS ||
          !ek_shaderc_field_parse(skd_string_drop(arg, 10), &s->fields[s->field_count++])) bad = true;
    }
    else if (!skd_slice_data(input) && !skd_string_begins(arg, SKD_STRING("-"))) input = arg;
    else bad = true;
  }
  if (bad || !skd_slice_data(input) || !skd_slice_data(output)) {
    host_fini(&s->host);
    free(s);
    return ek_shaderc_usage();
  }
  // The input's own folder is searched first.
  SKDLength slash = skd_string_length(input);
  while (slash > 0 && skd_slice_load(input, slash - 1) != '/' && skd_slice_load(input, slash - 1) != '\\') slash--;
  s->dirs[0] = slash > 1 ? skd_string_make(skd_slice_data(input), slash - 1) : (slash == 1 ? SKD_STRING("/") : SKD_STRING("."));
  s->dir_count++;

  SKDContext *ctx = &s->host.context;
  SKDIRModule compiled, linked;
  skd_ir_module_init(&compiled, ctx);
  skd_ir_module_init(&linked, ctx);
  SKDIRModule *built = &compiled;
  SKDStatus status = ek_shaderc_compile(s, input, &compiled);
  // The imported modules' functions linked in (sema only saw their declarations), then the features' values.
  if (status == SKD_STATUS_OK && s->module_count) {
    const SKDIRModule *parts[EK_SHADERC_MAX_MODULES + 1u];
    parts[0] = &compiled;
    for (u32 i = 0; i < s->module_count; i++) parts[1u + i] = &s->modules[i];
    const SKDEvalOptions eval = skd_eval_default_options();
    status = skd_link(&linked, parts, 1u + s->module_count, &eval, ctx);
    built = &linked;
  }
  if (status == SKD_STATUS_OK && s->field_count) status = ek_shaderc_instantiate(s, built);
  if (status == SKD_STATUS_OK) {
    ek_shaderc_fast_math(built);
    SKDOptStats stats;
    status = skd_opt(built, SKD_OPT_ALL, &stats, ctx);
  }

  // The entry points, in the module's order.
  SKDString entries[EK_SHADERC_MAX_ENTRIES];
  u32 entry_count = 0;
  if (status == SKD_STATUS_OK) {
    for skd_slice_each(SKDIRFunction *const, elem, built->functions) {
      const SKDIRFunction *fn = *elem;
      if (fn->stage == SKD_IR_STAGE_NONE || !skd_ir_body(fn)) continue;
      if (entry_count == EK_SHADERC_MAX_ENTRIES) {
        fprintf(stderr, "%.*s: more than %u entry points\n", (int)skd_string_length(input),
                (const char *)skd_slice_data(input), EK_SHADERC_MAX_ENTRIES);
        status = SKD_STATUS_INVALID;
        break;
      }
      entries[entry_count++] = fn->symbol.name;
    }
    if (status == SKD_STATUS_OK && entry_count == 0) {
      fprintf(stderr, "%.*s: no entry point ([[stage(...)]] function)\n", (int)skd_string_length(input),
              (const char *)skd_slice_data(input));
      status = SKD_STATUS_INVALID;
    }
  }

  SKDBufferStream codes[EK_SHADERC_MAX_ENTRIES];
  SKDString bytes[EK_SHADERC_MAX_ENTRIES];
  for (u32 i = 0; i < entry_count; i++) skd_buffer_stream_init(&codes[i], SKD_NULLPTR, &s->host.heap);
  bool wgsl = skd_string_equal(s->target, SKD_STRING("WGSL"));
  for (u32 i = 0; i < entry_count && status == SKD_STATUS_OK; i++) {
    status = ek_shaderc_gen(s, built, wgsl ? SKD_STRING("") : entries[i], &codes[i], &bytes[i]);
    if (wgsl) break; // one module with them all
  }

  if (status == SKD_STATUS_OK) {
    SKDFileStream file;
    status = host_open(&s->host, output, &file);
    if (status == SKD_STATUS_OK) {
      SKDStream *out = &file.stream;
      if (wgsl) {
        skd_stream_write(out, skd_slice_data(bytes[0]), skd_string_length(bytes[0]));
      } else if (s->text) {
        for (u32 i = 0; i < entry_count; i++) {
          if (entry_count > 1) skd_fmt(out, "// entry {}\n", entries[i]);
          skd_stream_write(out, skd_slice_data(bytes[i]), skd_string_length(bytes[i]));
        }
      } else if (entry_count == 1) {
        skd_stream_write(out, skd_slice_data(bytes[0]), skd_string_length(bytes[0]));
      } else {
        ek_shaderc_put_u32(out, EK_GPU_SHADER_PACK_MAGIC);
        ek_shaderc_put_u32(out, EK_GPU_SHADER_PACK_VERSION);
        ek_shaderc_put_u32(out, entry_count);
        for (u32 i = 0; i < entry_count; i++) {
          u32 name_len = (u32)skd_string_length(entries[i]);
          ek_shaderc_put_u32(out, name_len);
          skd_stream_write(out, skd_slice_data(entries[i]), name_len);
          static const u8 zeros[4] = { 0 };
          skd_stream_write(out, zeros, (4u - (name_len & 3u)) & 3u);
          ek_shaderc_put_u32(out, (u32)skd_string_length(bytes[i]));
          skd_stream_write(out, skd_slice_data(bytes[i]), skd_string_length(bytes[i]));
        }
      }
      status = host_close(&s->host, output, &file);
    }
  }

  for (u32 i = 0; i < entry_count; i++) skd_buffer_stream_fini(&codes[i]);
  skd_ir_module_fini(&linked);
  skd_ir_module_fini(&compiled);
  for (u32 i = 0; i < s->module_count; i++) skd_ir_module_fini(&s->modules[i]);
  int code = host_exit(&s->host, status);
  free(s);
  return code;
}
