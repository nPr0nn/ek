#ifndef EK_GPU_PACK_H
#define EK_GPU_PACK_H

// A shader pack: several SPIR-V modules in one file, one per entry point, for compilers that write one entry point
// per module (ek_shaderc, ek/shaders/ek_shaderc.c). ek_gpu_shader_create takes it as it takes plain SPIR-V, and a
// pipeline stage names its entry as usual. Little-endian u32s:
//
//   magic, version, count, then count times: name length, name (padded to 4 bytes), code length, code (SPIR-V)
#define EK_GPU_SHADER_PACK_MAGIC 0x50534b45u // "EKSP"
#define EK_GPU_SHADER_PACK_VERSION 1u
#define EK_GPU_SHADER_PACK_MAX_ENTRIES 24u // vx_terrain.bento has 21

#endif
