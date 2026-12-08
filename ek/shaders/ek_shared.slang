// Shared by every engine shader: the binding convention of ek_gpu.h.
//
// Group (set) 0 is per-draw data from the frame's transient memory:
//   binding 0  uniform buffer, at most EK_GPU_UNIFORM_RANGE (8192) bytes
//   binding 1  read-only storage buffer, at most EK_GPU_STORAGE_RANGE (1 MB)
//   binding 2  read-only storage buffer: the frame's whole transient memory
//   binding 3  read-only storage buffer: global buffer 0 (persistent; glyph curves)
//   binding 4  read-only storage buffer: global buffer 1 (persistent; mesh vertices)
// A shader declares the struct types it reads through them:
//
//   EK_UNIFORM(MyUniform) u;
//   EK_STORAGE(MyItem) items;
//   EK_FRAME_STORAGE(MyItem) all; // all[transient offset / sizeof(MyItem)]
//
// Group (set) 1 is the draw's 8 textures then a depth texture (shadow maps), group 2 their 8 samplers then a
// comparison sampler (ek_gpu_bind_textures): textures and samplers in sets of their own, numbered from 0, as
// Shokado (Bento shaders) places them.
//
//   EK_TEXTURE(0) tex0;  ...  EK_TEXTURE(7) tex7;
//   EK_SAMPLER(0) smp0;  ...  EK_SAMPLER(7) smp7;
//   EK_DEPTH_TEXTURE shadow_map;  EK_COMPARE_SAMPLER shadow_cmp;
//     shadow_map.SampleCmpLevelZero(shadow_cmp, uv, depth): 1 where depth >= stored
//
// Group 3 is the bindless arrays (below).
//
// Matrices are column-major in memory (ek_mat4_t): mul(m, v) transforms v.

#define EK_UNIFORM(T) [[vk::binding(0, 0)]] ConstantBuffer<T>
#define EK_STORAGE(T) [[vk::binding(1, 0)]] StructuredBuffer<T>
#define EK_FRAME_STORAGE(T) [[vk::binding(2, 0)]] StructuredBuffer<T>
#define EK_GLOBAL_STORAGE(T) [[vk::binding(3, 0)]] StructuredBuffer<T>
#define EK_GLOBAL_STORAGE_1(T) [[vk::binding(4, 0)]] StructuredBuffer<T>
#define EK_TEXTURE(slot) [[vk::binding(slot, 1)]] Texture2D
#define EK_SAMPLER(slot) [[vk::binding(slot, 2)]] SamplerState
#define EK_DEPTH_TEXTURE [[vk::binding(8, 1)]] DepthTexture2D
#define EK_COMPARE_SAMPLER [[vk::binding(8, 2)]] SamplerComparisonState
// Bindless textures (ek_gpu_bindless; built with -DEK_BINDLESS, Vulkan only): group 3 is every texture (binding 0)
// and every sampler (binding 2), indexed (NonUniformResourceIndex where the index varies in a draw). Comparison
// samplers are in the sampler array too: the two declarations below are one binding seen as two types. Must match
// ek_gpu.h.
#define EK_BINDLESS_TEXTURES 4096
#define EK_BINDLESS_SAMPLERS 64
#define EK_BINDLESS_TEXTURE_ARRAY [[vk::binding(0, 3)]] Texture2D
#define EK_BINDLESS_SAMPLER_ARRAY [[vk::binding(2, 3)]] SamplerState
#define EK_BINDLESS_COMPARE_SAMPLER_ARRAY [[vk::binding(2, 3)]] SamplerComparisonState

// Clip space is y-up with depth 0..1 on every backend (the Vulkan backend
// flips its viewport). Screen space is pixels from the top left, y down.
float4 ek_screen_to_clip(float2 p, float2 screen_size) {
  return float4(p.x / screen_size.x * 2.0 - 1.0, 1.0 - p.y / screen_size.y * 2.0, 0.0, 1.0);
}
