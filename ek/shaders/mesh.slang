// The 3D renderer's shader (ek/render/ek_render_mesh.c): meshes with glTF's
// metallic-roughness PBR, see-through transmission, up to 1024 lights (first 64
// in the scene uniform's constant cache, the rest in frame memory), shadow atlas,
// sky, backdrop copy and debug lines, into a scene's HDR image (sprite.slang's
// KIND_SCENE tonemaps it into the 2D pass).
//
// Vertices are pulled from global buffer 1 (every mesh's, 32 bytes each,
// from the instance's vertex_base: draws pass no base vertex);
// instances (80 bytes) come per draw through the storage binding; materials,
// overflow lights and lines are records of float4s in the frame's transient
// memory, found from offsets in the scene uniform. Built twice on Vulkan:
// 8 slots (WebGPU and EK_BINDLESS=0) and -DEK_BINDLESS (descriptor indexing,
// batching draws across materials).
#include "ek_shared.slang"

// Must match ek_render_scene_uniform_t.
struct Scene {
  float4x4 view_proj; // the camera's (a shadow view's in the shadow pass)
  float4 camera;      // xyz: position; w: exposure
  float4 forward;     // xyz: the camera's forward; w: the view depth where the sun's shadows start fading out
  float4 sky;         // rgb: ambient from above (linear); w: bindless env texture|sampler word (bits)
  float4 ground;      // rgb: ambient from below; w: bindless shadow texture|sampler word (bits)
  float4 viewport;    // width, height, 1 / width, 1 / height
  float4 splits;      // the cascades' far ends (view depth)
  float4 atlas;       // xy: shadow atlas texel in uv; z: where sun shadows end; w: bindless backdrop word (bits)
  uint4 info;         // x: lights, y: overflow lights' first float4 (frame memory, >= 64), z: materials' first, w: flags
  uint4 info2;        // x: lines' first float4 (frame memory); y: shadow views' first float4 (data); z: the sun's
                      // cascades; w: the environment record's first float4 (data) + 1 (0: none, the sky/ground pair lights)
  // What every lit pixel reads (ek_render_mesh.c's EK_R3D_DATA_*): the
  // environment's record, the shadow views, the first 64 lights. Only the main
  // pass's uniform has it: the shadow, copy and line passes' are the header alone.
  float4 fog;         // x: density at height z (per unit), y: its falloff per unit up, w: the sun glow's anisotropy
  float4 fog_color;   // rgb: the air's own light (linear); w: 1 to use it, 0 for the environment's along the view
  float4 fog_sun;     // xyz: towards the sun; w: the most the fog hides
  float4 fog_light;   // rgb: the sunlight the fog scatters (linear)
  float4 data[440];
};
static const uint SCENE_SHADOWS = 1u;
static const uint DATA_LIGHTS = 184u;    // EK_R3D_DATA_LIGHTS (16 + 28 * 6)
static const uint UNIFORM_LIGHTS = 64u;  // EK_R3D_UNIFORM_LIGHTS

// Must match ek_render_instance_t.
struct Instance {
  float4 r0, r1, r2; // the model matrix's rows (affine)
  float4 uv_rect;    // uv * zw + xy
  uint material;     // index into the frame's material table
  uint tint;         // sRGB RGBA bytes, straight alpha
  uint flags;        // bindless: 0x80000000 | (tex | smp << 16) when overriding base texture; 0x40000000: casts no shadow
  uint vertex_base;  // the mesh's first vertex in the mesh buffer
};

// Material records: 6 float4s (ek_render_material_record_t).
static const uint MATERIAL_FLOAT4S = 6u;
static const uint MATERIAL_MASK = 2u; // (1: unused)
static const uint MATERIAL_BLEND = 4u;
static const uint MATERIAL_UNLIT = 8u;
static const uint MATERIAL_DOUBLE_SIDED = 16u;
static const uint MATERIAL_NORMAL_MAP = 32u;
static const uint MATERIAL_TRANSMISSIVE = 64u;

// Light records: 4 float4s (ek_render_light_record_t).
static const uint LIGHT_DIRECTIONAL = 0u;
static const uint LIGHT_POINT = 1u;
static const uint LIGHT_SPOT = 2u;

EK_UNIFORM(Scene) scene;
EK_STORAGE(Instance) instances;
EK_FRAME_STORAGE(float4) frame;
EK_GLOBAL_STORAGE_1(uint4) vertices; // two per vertex

#ifdef EK_BINDLESS
EK_BINDLESS_TEXTURE_ARRAY textures[EK_BINDLESS_TEXTURES];
EK_BINDLESS_SAMPLER_ARRAY samplers[EK_BINDLESS_SAMPLERS];
EK_BINDLESS_COMPARE_SAMPLER_ARRAY cmp_samplers[EK_BINDLESS_SAMPLERS];

float4 sample_tex(uint word, float2 uv) {
  return textures[NonUniformResourceIndex(word & 0xFFFFu)].Sample(
    samplers[NonUniformResourceIndex(word >> 16)], uv);
}

float4 sample_level(uint word, float2 uv, float level) {
  return textures[NonUniformResourceIndex(word & 0xFFFFu)].SampleLevel(
    samplers[NonUniformResourceIndex(word >> 16)], uv, level);
}
#else
// A material's textures (white when it has none; the normal map: flat).
EK_TEXTURE(0) tex0; // base colour: sRGB, premultiplied
EK_SAMPLER(0) smp0;
EK_TEXTURE(1) tex1; // metal-rough: green roughness, blue metallic
EK_SAMPLER(1) smp1;
EK_TEXTURE(2) tex2; // normal: tangent space, +Y up the texture
EK_SAMPLER(2) smp2;
EK_TEXTURE(3) tex3; // occlusion: red
EK_SAMPLER(3) smp3;
EK_TEXTURE(4) tex4; // emissive: sRGB
EK_SAMPLER(4) smp4;
EK_TEXTURE(5) env_map; // the scene's radiance: lat-long, level k prefiltered for roughness k / (levels - 1)
EK_SAMPLER(5) env_smp;
EK_TEXTURE(6) tex6; // transmission: red
EK_SAMPLER(6) smp6;
EK_TEXTURE(7) backdrop_map; // opaque scene copy for see-through glass (and source for copy_fs)
EK_SAMPLER(7) backdrop_smp;
EK_DEPTH_TEXTURE shadow_map;
EK_COMPARE_SAMPLER shadow_cmp;
#endif

static const float PI = 3.14159265358979;

float3 srgb_to_linear(float3 c) {
  return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

// sRGB bytes, straight alpha -> linear, straight alpha.
float4 unpack_color(uint c) {
  float4 v = float4(float(c & 255u), float((c >> 8) & 255u), float((c >> 16) & 255u), float(c >> 24)) / 255.0;
  return float4(srgb_to_linear(v.rgb), v.a);
}

float snorm16(uint bits) {
  return max(float(int(bits << 16) >> 16) / 32767.0, -1.0);
}

// ek_mesh_oct_decode.
float3 oct_decode(uint packed) {
  float2 e = float2(snorm16(packed & 0xFFFFu), snorm16(packed >> 16));
  float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
  if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * select(n.xy >= 0.0, float2(1.0), float2(-1.0));
  return normalize(n);
}

struct MeshVertex {
  float3 position;
  float3 normal;
  float4 tangent; // w: the bitangent's sign
  float2 uv;
  uint color;
};

MeshVertex load_vertex(uint id) {
  uint4 a = vertices[id * 2u];
  uint4 b = vertices[id * 2u + 1u];
  MeshVertex v;
  v.position = asfloat(a.xyz);
  v.normal = oct_decode(a.w);
  v.uv = asfloat(b.xy);
  v.color = b.z;
  v.tangent = float4(oct_decode(b.w & ~1u), (b.w & 1u) != 0u ? -1.0 : 1.0);
  return v;
}

float3 to_world(Instance i, float3 p) {
  float4 h = float4(p, 1.0);
  return float3(dot(i.r0, h), dot(i.r1, h), dot(i.r2, h));
}

// Normals through the cofactor of the 3x3 part: the inverse transpose up to
// scale, without an inverse; a mirroring transform flips it back out.
float3 normal_to_world(Instance i, float3 n) {
  float3 c0 = float3(i.r0.x, i.r1.x, i.r2.x), c1 = float3(i.r0.y, i.r1.y, i.r2.y), c2 = float3(i.r0.z, i.r1.z, i.r2.z);
  float3 x = cross(c1, c2), y = cross(c2, c0), z = cross(c0, c1);
  float det = dot(c0, x);
  return normalize(n.x * x + n.y * y + n.z * z) * (det < 0.0 ? -1.0 : 1.0);
}

struct MeshOut {
  float4 position : SV_Position;
  float3 world : TEXCOORD0;
  float3 normal : TEXCOORD1;
  float2 uv : TEXCOORD2;
  float4 color : TEXCOORD3; // linear, straight alpha: vertex colour times tint
  nointerpolation uint material : TEXCOORD4;
  float4 tangent : TEXCOORD5; // world; w: the bitangent's sign
  nointerpolation uint tex_override : TEXCOORD6; // the instance's flags
};

[shader("vertex")]
MeshOut mesh_vs(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
  Instance inst = instances[instance_id];
  MeshVertex v = load_vertex(vertex_id + inst.vertex_base);
  MeshOut o;
  o.world = to_world(inst, v.position);
  o.normal = normal_to_world(inst, v.normal);
  // Tangents follow the surface: the model matrix itself; a mirroring one flips the bitangent.
  float3 c0 = float3(inst.r0.x, inst.r1.x, inst.r2.x), c1 = float3(inst.r0.y, inst.r1.y, inst.r2.y), c2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
  float3 t = v.tangent.x * c0 + v.tangent.y * c1 + v.tangent.z * c2;
  o.tangent = float4(dot(t, t) > 1e-20 ? normalize(t) : float3(1.0, 0.0, 0.0), v.tangent.w * (dot(c0, cross(c1, c2)) < 0.0 ? -1.0 : 1.0));
  o.position = mul(scene.view_proj, float4(o.world, 1.0));
  o.uv = v.uv * inst.uv_rect.zw + inst.uv_rect.xy;
  o.color = unpack_color(v.color) * unpack_color(inst.tint);
  o.material = inst.material;
  o.tex_override = inst.flags;
  return o;
}

// The shadow pass: positions only, no fragment stage.
[shader("vertex")]
float4 shadow_vs(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) : SV_Position {
  Instance inst = instances[instance_id];
  return mul(scene.view_proj, float4(to_world(inst, load_vertex(vertex_id + inst.vertex_base).position), 1.0));
}

// Shadow views: 6 float4s each (ek_render_mesh.c): the matrix's rows (world
// to the tile's clip space), the tile in atlas uv (offset, size), then x: a
// texel's world size (at distance 1 for perspective views), y: perspective,
// z: soft shadows' radius in texels (0: the 3x3 filter).
static const uint VIEW_FLOAT4S = 6u;

float shadow_compare(float2 at, float z) {
#ifdef EK_BINDLESS
  uint sw = asuint(scene.ground.w);
  return textures[NonUniformResourceIndex(sw & 0xFFFFu)].SampleCmpLevelZero(cmp_samplers[NonUniformResourceIndex(sw >> 16)], at, z);
#else
  return shadow_map.SampleCmpLevelZero(shadow_cmp, at, z);
#endif
}

// 1 lit, 0 in shadow, from one view: 3x3 taps of the hardware's 2x2
// comparison filter, kept inside the view's tile. The lookup moves along the
// normal by about a texel's world size there (normal offset).
// Soft (info.z > 0, orthographic views): 16 taps on a spiral of that radius in texels, turned by a noise fixed to the
// shadow map's texels, each compared at the depth the receiver's plane has there (mesh.bento says more).
float shadow_view(uint view, float3 world, float3 n) {
  uint b = scene.info2.y + view * VIEW_FLOAT4S;
  float4 r0 = scene.data[b], r1 = scene.data[b + 1u], r2 = scene.data[b + 2u], r3 = scene.data[b + 3u];
  float4 rect = scene.data[b + 4u], info = scene.data[b + 5u];
  float4 h = float4(world, 1.0);
  float w = dot(r3, h);
  float offset = info.x * (info.y > 0.0 ? max(w, 0.0) : 1.0) * 1.5;
  h = float4(world + n * offset, 1.0);
  float4 c = float4(dot(r0, h), dot(r1, h), dot(r2, h), dot(r3, h));
  if (c.w <= 0.0) return 1.0;
  float3 p = c.xyz / c.w;
  float2 uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
  if (any(uv < 0.0) || any(uv > 1.0) || p.z < 0.0 || p.z > 1.0) return 1.0; // outside the view: lit
  float2 texel = scene.atlas.xy;
  float2 lo = rect.xy + texel * 1.5, hi = rect.xy + rect.zw - texel * 1.5;
  float2 at = clamp(rect.xy + uv * rect.zw, lo, hi);
  float sum = 0.0;
  float soft = info.z;
  if (soft > 0.0 && info.y == 0.0) {
    float3 m = float3(dot(r0.xyz, n) / dot(r0.xyz, r0.xyz), dot(r1.xyz, n) / dot(r1.xyz, r1.xyz), dot(r2.xyz, n) / dot(r2.xyz, r2.xyz));
    float mz = abs(m.z) > 1e-6 ? m.z : 1e-6;
    float2 grad = float2(-2.0 * m.x / mz, 2.0 * m.y / mz);
    float room = 4.0 * soft * info.x * length(r2.xyz) / max(soft * texel.x / rect.z, 1e-8);
    float gl = length(grad);
    if (gl > room) grad *= room / gl;
    float2 q = at / texel;
    float turn = 6.2831853 * frac(52.9829189 * frac(0.06711056 * q.x + 0.00583715 * q.y));
    for (uint k = 0u; k < 16u; k++) {
      float a = float(k) * 2.3999632 + turn;
      float2 o = float2(cos(a), sin(a)) * (sqrt((float(k) + 0.5) / 16.0) * soft) * texel;
      float2 tap = clamp(at + o, lo, hi);
      sum += shadow_compare(tap, p.z + dot(grad, (tap - at) / rect.zw));
    }
    return sum / 16.0;
  }
  for (int y = -1; y <= 1; y++) {
    for (int x = -1; x <= 1; x++) sum += shadow_compare(at + float2(x, y) * texel, p.z);
  }
  return sum / 9.0;
}

// GGX distribution, height-correlated Smith visibility, Schlick Fresnel.
float3 brdf(float3 n, float3 v, float3 l, float3 albedo, float metallic, float roughness, float3 f0, float diffuse_scale) {
  float3 h = normalize(v + l);
  float nl = saturate(dot(n, l)), nv = max(dot(n, v), 1e-4), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
  float a = roughness * roughness, a2 = a * a;
  float d = nh * nh * (a2 - 1.0) + 1.0;
  float D = a2 / (PI * d * d);
  float vis = 0.5 / (nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2) + 1e-5);
  float3 F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
  float3 diffuse = (1.0 - F) * (1.0 - metallic) * diffuse_scale * albedo / PI;
  return (diffuse + D * vis * F) * nl;
}

// Karis's analytic fit of the split-sum environment BRDF (mobile).
float3 env_brdf(float3 f0, float roughness, float nv) {
  float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
  float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
  float4 r = roughness * c0 + c1;
  float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
  float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
  return f0 * ab.x + ab.y;
}

float3 hemisphere(float3 dir) {
  return lerp(scene.ground.rgb, scene.sky.rgb, dir.y * 0.5 + 0.5);
}

// Environments (render/ek_environment.h): the same lat-long mapping as the
// C bake, -Z in the middle, up at the top.
float2 env_uv(float3 d) {
  return float2(atan2(d.x, -d.z) / (2.0 * PI) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / PI);
}

// Irradiance / pi from the record's 9 harmonics (the basis of ek_env_sh_basis).
float3 env_irradiance(uint b, float3 n) {
  float3 c = scene.data[b].rgb * 0.282095;
  c += scene.data[b + 1u].rgb * (0.488603 * n.y) + scene.data[b + 2u].rgb * (0.488603 * n.z) + scene.data[b + 3u].rgb * (0.488603 * n.x);
  c += scene.data[b + 4u].rgb * (1.092548 * n.x * n.y) + scene.data[b + 5u].rgb * (1.092548 * n.y * n.z);
  c += scene.data[b + 6u].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0)) + scene.data[b + 7u].rgb * (1.092548 * n.x * n.z);
  c += scene.data[b + 8u].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
  return max(c, float3(0.0));
}

// The sampler repeats (longitude wraps); latitude must not: v stays half a
// texel of the coarser level read from the poles, or a lookup straight up
// would blend in the bottom row (the ground). inv_h: 1 / level 0's height.
float3 env_radiance(float3 d, float level, float inv_h) {
  float2 uv = env_uv(d);
  float half_texel = 0.5 * exp2(ceil(level)) * inv_h;
  uv.y = clamp(uv.y, half_texel, 1.0 - half_texel);
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.sky.w), uv, level).rgb;
#else
  return env_map.SampleLevel(env_smp, uv, level).rgb;
#endif
}

// Exponential height fog (ek_scene_shared.bento's twin).
float3 fog_inscatter(float3 d) {
  float3 c = scene.fog_color.xyz;
  if (scene.fog_color.w < 0.5) {
    if (scene.info2.w != 0u) {
      float4 p = scene.data[scene.info2.w - 1u + 13u];
      c = env_radiance(normalize(float3(d.x, max(d.y, 0.06), d.z)), max(p.y - 1.0, 0.0), p.w) * p.x;
    } else {
      c = hemisphere(float3(0.0, 0.35, 0.0));
    }
  }
  float g = scene.fog.w;
  if (g > 0.0) {
    float k = 1.0 + g * g - 2.0 * g * dot(d, scene.fog_sun.xyz);
    c += scene.fog_light.xyz * ((1.0 - g * g) / max(k * sqrt(k), 1e-4));
  }
  return c;
}

float fog_amount(float3 d, float t) {
  float a = scene.fog.x;
  if (a <= 0.0) return 0.0;
  float b = max(scene.fog.y, 1e-6);
  float start = a * exp(clamp(-b * (scene.camera.y - scene.fog.z), -80.0, 80.0));
  float k = b * d.y;
  float depth;
  if (t < 0.0) {
    depth = k > 1e-5 ? start / k : 1e9;
  } else {
    float x = k * t;
    depth = start * t * (abs(x) > 1e-4 ? (1.0 - exp(clamp(-x, -80.0, 80.0))) / x : 1.0 - 0.5 * x);
  }
  return (1.0 - exp(-depth)) * scene.fog_sun.w;
}

float3 apply_fog(float3 color, float3 world) {
  if (scene.fog.x <= 0.0) return color;
  float3 to = world - scene.camera.xyz;
  float t = length(to);
  float3 d = to / max(t, 1e-6);
  return lerp(color, fog_inscatter(d), fog_amount(d, t));
}

float3 sample_backdrop(float2 uv) {
  uv = clamp(uv, float2(0.001, 0.001), float2(0.999, 0.999));
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.atlas.w), uv, 0.0).rgb;
#else
  return backdrop_map.SampleLevel(backdrop_smp, uv, 0.0).rgb;
#endif
}

// Frosted glass: clear glass reads one refracted sample, rough glass blurs over a small disk.
float3 sample_transmission(float2 uv, float roughness) {
  float3 c = sample_backdrop(uv);
  if (roughness <= 0.04) return c;
  float r = roughness * roughness * 0.018;
  float2 aspect = float2(scene.viewport.y * scene.viewport.z, 1.0);
  float2 o = r * aspect;
  c += sample_backdrop(uv + float2( o.x,  0.0));
  c += sample_backdrop(uv + float2(-o.x,  0.0));
  c += sample_backdrop(uv + float2( 0.0,  o.y));
  c += sample_backdrop(uv + float2( 0.0, -o.y));
  c += sample_backdrop(uv + float2( o.x,  o.y) * 0.7071);
  c += sample_backdrop(uv + float2(-o.x,  o.y) * 0.7071);
  c += sample_backdrop(uv + float2( o.x, -o.y) * 0.7071);
  c += sample_backdrop(uv + float2(-o.x, -o.y) * 0.7071);
  return c / 9.0;
}

// A sky's sun: level 0 leaves it out (a few texels across, it would be a
// blob), so it is drawn here, a limb-darkened disc like ek_env_sun_disc.
// x: the distance from its centre in radii (big without a sun or behind).
float env_sun_x(uint eb, float3 d) {
  float4 s = scene.data[eb + 14u];
  if (s.w <= 0.0 || dot(d, s.xyz) <= 0.0 || d.y < 0.0) return 4.0; // none, behind, or under the ground
  return asin(min(length(cross(d, s.xyz)), 1.0)) / s.w; // the sine: precise near the centre
}

float3 env_sun(uint eb, float x, float edge) {
  float cover = saturate((1.0 - x) / max(edge, 1e-4) + 0.5);
  float mu = sqrt(saturate(1.0 - x * x));
  return scene.data[eb + 15u].rgb * (cover * (1.0 - 0.6 * (1.0 - mu)));
}

[shader("fragment")]
float4 mesh_fs(MeshOut i, bool front : SV_IsFrontFace) : SV_Target {
  uint mb = scene.info.z + i.material * MATERIAL_FLOAT4S;
  float4 m0 = frame[mb], m1 = frame[mb + 1u], m2 = frame[mb + 2u], m3 = frame[mb + 3u];
#ifdef EK_BINDLESS
  float4 m4 = frame[mb + 4u], m5 = frame[mb + 5u];
  uint base_w = (i.tex_override & 0x80000000u) != 0u ? (i.tex_override & 0x3FFFFFFFu) : asuint(m4.x);
  float4 t = sample_tex(base_w, i.uv);
  float4 mr = sample_tex(asuint(m4.y), i.uv);
  float3 nt = sample_tex(asuint(m4.z), i.uv).xyz;
  float ao = sample_tex(asuint(m4.w), i.uv).r;
  float4 et = sample_tex(asuint(m5.x), i.uv);
  float tr_tex = sample_tex(asuint(m5.y), i.uv).r;
#else
  // Sampled first and always (WGSL wants derivatives in uniform control
  // flow): materials without a texture bind white (a flat normal map).
  float4 t = tex0.Sample(smp0, i.uv); // premultiplied
  float4 mr = tex1.Sample(smp1, i.uv);
  float3 nt = tex2.Sample(smp2, i.uv).xyz;
  float ao = tex3.Sample(smp3, i.uv).r;
  float4 et = tex4.Sample(smp4, i.uv);
  float tr_tex = tex6.Sample(smp6, i.uv).r;
#endif
  uint flags = asuint(m2.z);
  float4 base = m0 * i.color * float4(t.a > 0.0 ? t.rgb / t.a : float3(0.0), t.a);
  if ((flags & MATERIAL_MASK) != 0u && base.a < m1.w) discard;
  float transmission = (flags & MATERIAL_TRANSMISSIVE) != 0u ? saturate(m3.y * tr_tex) : 0.0;
  float alpha = (flags & MATERIAL_BLEND) != 0u ? base.a : 1.0;
  if ((flags & MATERIAL_UNLIT) != 0u) return float4(base.rgb * alpha, alpha);

  float3 n = normalize(i.normal);
  float3 gn = front ? n : -n; // the surface's own, for shadow offsets
  if ((flags & MATERIAL_NORMAL_MAP) != 0u) {
    float3 tg = normalize(i.tangent.xyz - n * dot(n, i.tangent.xyz));
    float3 bt = cross(n, tg) * i.tangent.w;
    float3 m = nt * 2.0 - 1.0;
    m.xy *= m2.w;
    n = normalize(tg * m.x + bt * m.y + n * max(m.z, 1e-3));
  }
  if (!front) n = -n; // double-sided: the back is lit as a front
  float3 v = normalize(scene.camera.xyz - i.world);
  float metallic = saturate(m2.x * mr.b), roughness = clamp(m2.y * mr.g, 0.02, 1.0);
  float occlusion = lerp(1.0, ao, m3.x);
  float ior = m3.z > 0.0 ? m3.z : 1.5;
  float f0_diel = (ior - 1.0) / (ior + 1.0);
  f0_diel = f0_diel * f0_diel;
  float3 f0 = lerp(float3(f0_diel), base.rgb, metallic);
  float diffuse_scale = 1.0 - transmission;

  float3 color = float3(0.0);
  uint count = scene.info.x;
  for (uint l = 0u; l < count; l++) {
    float4 l0, l1, l2, l3;
    if (l < UNIFORM_LIGHTS) {
      uint lb = DATA_LIGHTS + l * 4u;
      l0 = scene.data[lb]; l1 = scene.data[lb + 1u]; l2 = scene.data[lb + 2u]; l3 = scene.data[lb + 3u];
    } else {
      uint lb = scene.info.y + (l - UNIFORM_LIGHTS) * 4u;
      l0 = frame[lb]; l1 = frame[lb + 1u]; l2 = frame[lb + 2u]; l3 = frame[lb + 3u];
    }
    uint kind = asuint(l1.w);
    uint views = (scene.info.w & SCENE_SHADOWS) != 0u ? asuint(l3.z) : 0u; // its first shadow view + 1
    float3 dir;
    float strength = 1.0;
    // The shadow view to look up (+ 1; 0: none), found first so the lookup's
    // nine taps are in the shader once (three copies spilled registers: on
    // Intel the loop cost three times what it does now).
    uint view = 0u;
    float fade = 0.0; // the sun's shadows fading out over the last tenth of their distance
    if (kind == LIGHT_DIRECTIONAL) {
      dir = -l1.xyz;
      float depth = dot(i.world - scene.camera.xyz, scene.forward.xyz);
      if (views != 0u && depth < scene.atlas.z) { // the cascade the view depth falls in
        uint c = 0u;
        while (c + 1u < scene.info2.z && depth > scene.splits[c]) c++;
        view = views + c;
        fade = saturate((depth - scene.forward.w) / max(scene.atlas.z - scene.forward.w, 1e-4));
      }
    } else {
      float3 to = l0.xyz - i.world;
      float d2 = max(dot(to, to), 1e-4);
      dir = to * rsqrt(d2);
      // Inverse square, windowed to reach 0 at the range (Karis 2013).
      float w = saturate(1.0 - pow(d2 / (l0.w * l0.w), 2.0));
      strength = w * w / (d2 + 1.0);
      if (kind == LIGHT_SPOT) {
        float cd = dot(-dir, l1.xyz);
        float s = saturate((cd - l3.x) * l3.y);
        strength *= s * s;
      }
      if (views != 0u) {
        view = views;
        if (kind == LIGHT_POINT) { // the cube face (+X -X +Y -Y +Z -Z) the light looks through to here
          float3 a = abs(to);
          view += a.x >= a.y && a.x >= a.z ? (to.x <= 0.0 ? 0u : 1u) : a.y >= a.z ? (to.y <= 0.0 ? 2u : 3u) : (to.z <= 0.0 ? 4u : 5u);
        }
      }
    }
    // Facing away (brdf would give 0) or out of reach: no light, and no taps.
    if (strength <= 0.0 || dot(n, dir) <= 0.0) continue;
    if (view != 0u) strength *= lerp(shadow_view(view - 1u, i.world, gn), 1.0, fade);
    // Intensity 1 shows a white surface facing the light at full colour: pi
    // cancels Lambert's 1 / pi.
    color += brdf(n, v, dir, base.rgb, metallic, roughness, f0, diffuse_scale) * l2.rgb * (strength * PI);
  }
  float nv = max(dot(n, v), 1e-4);
  float3 r = reflect(-v, n);
  float3 diffuse_light, specular_light;
  if (scene.info2.w != 0u) { // image-based: the harmonics, and the level made for this roughness
    uint eb = scene.info2.w - 1u;
    float4 p = scene.data[eb + 13u];
    diffuse_light = env_irradiance(eb, n) * p.x;
    float level = roughness * p.y;
    specular_light = env_radiance(r, level, p.w);
    // The sun fades as level 0 does (between levels 0 and 1 the sampler
    // blends them; level 1 on has it baked in). The rim: a tenth of the radius.
    specular_light += env_sun(eb, env_sun_x(eb, r), 0.1) * saturate(1.0 - level);
    specular_light *= p.x;
  } else {
    diffuse_light = hemisphere(n);
    specular_light = hemisphere(r);
  }
  float3 spec_env = env_brdf(f0, roughness, nv);
  color += diffuse_light * base.rgb * (1.0 - metallic) * diffuse_scale * occlusion;
  color += specular_light * spec_env * occlusion;
  if (transmission > 0.0) {
    float2 screen_uv = i.position.xy * scene.viewport.zw;
    float3 refr = refract(-v, n, 1.0 / ior);
    float2 refr_uv = screen_uv;
    if (dot(refr, refr) > 1e-6) {
      float thickness = m3.w > 0.0 ? m3.w : 0.5;
      float4 clip = mul(scene.view_proj, float4(i.world + refr * thickness, 1.0));
      if (clip.w > 1e-4) {
        float2 p_uv = float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
        float2 delta = p_uv - screen_uv;
        float max_off = 0.12;
        float len = length(delta);
        if (len > max_off) delta *= max_off / len;
        refr_uv = screen_uv + delta;
      }
    }
    float3 bg = sample_transmission(refr_uv, roughness);
    color += bg * base.rgb * (1.0 - spec_env) * (1.0 - metallic) * transmission;
    alpha = lerp(alpha, 1.0, transmission);
  }
  color += m1.rgb * et.rgb; // emissive (white: the texture's opaque, premultiplied)
  color = apply_fog(color, i.world);
  return float4(color * alpha, alpha);
}

// ---------------------------------------------------------------------------
// The sky: a full-screen triangle; each pixel looks up the environment along
// its ray (the inverse view-projection's rows in the record). Opaque.

struct SkyOut {
  float4 position : SV_Position;
  float2 ndc : TEXCOORD0;
};

[shader("vertex")]
SkyOut sky_vs(uint vertex_id : SV_VertexID) {
  float2 p = float2(float((vertex_id << 1u) & 2u), float(vertex_id & 2u)) * 2.0 - 1.0;
  SkyOut o;
  o.position = float4(p, 0.0, 1.0); // the far plane (reverse-Z)
  o.ndc = p;
  return o;
}

[shader("fragment")]
float4 sky_fs(SkyOut i) : SV_Target {
  uint eb = scene.info2.w - 1u;
  float4 h = float4(i.ndc, 1.0, 1.0); // a point on the near plane
  float4 w = float4(dot(scene.data[eb + 9u], h), dot(scene.data[eb + 10u], h), dot(scene.data[eb + 11u], h), dot(scene.data[eb + 12u], h));
  float3 d = normalize(w.xyz / w.w - scene.camera.xyz);
  float4 p = scene.data[eb + 13u];
  float x = env_sun_x(eb, d);
  float edge = min(fwidth(x), 1.0); // a pixel: an antialiased rim
  float3 c = (env_radiance(d, p.z, p.w) + env_sun(eb, x, edge) * saturate(1.0 - p.z)) * p.x;
  float f = fog_amount(d, -1.0);
  if (f > 0.0) c = lerp(c, fog_inscatter(d), f);
  return float4(c, 1.0);
}

// ---------------------------------------------------------------------------
// Backdrop copy: full-screen triangle copying the resolved opaque HDR scene
// into the backdrop texture before transmissive glass draws.

struct CopyOut {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
CopyOut copy_vs(uint vertex_id : SV_VertexID) {
  float2 uv = float2(float((vertex_id << 1u) & 2u), float(vertex_id & 2u));
  CopyOut o;
  o.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 copy_fs(CopyOut i) : SV_Target {
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.atlas.w), i.uv, 0.0);
#else
  return backdrop_map.SampleLevel(backdrop_smp, i.uv, 0.0);
#endif
}

// ---------------------------------------------------------------------------
// Bloom (ek_render_mesh.c's ek_render3d_bloom; mesh.bento's twin): full-screen
// passes, the source in the backdrop's binding. viewport: the source's size and
// texel; camera: threshold, strength, 1 when the source is the scene's image.

float3 bloom_tap(float2 uv) {
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.atlas.w), uv, 0.0).rgb;
#else
  return backdrop_map.SampleLevel(backdrop_smp, uv, 0.0).rgb;
#endif
}

float bloom_luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

[shader("fragment")]
float4 bloom_down_fs(CopyOut i) : SV_Target {
  float2 t = scene.viewport.zw;
  float3 a = bloom_tap(i.uv + t * float2(-2, -2)), b = bloom_tap(i.uv + t * float2(0, -2)), c = bloom_tap(i.uv + t * float2(2, -2));
  float3 d = bloom_tap(i.uv + t * float2(-1, -1)), e = bloom_tap(i.uv + t * float2(1, -1));
  float3 f = bloom_tap(i.uv + t * float2(-2, 0)), g = bloom_tap(i.uv), h = bloom_tap(i.uv + t * float2(2, 0));
  float3 j = bloom_tap(i.uv + t * float2(-1, 1)), k = bloom_tap(i.uv + t * float2(1, 1));
  float3 m = bloom_tap(i.uv + t * float2(-2, 2)), n = bloom_tap(i.uv + t * float2(0, 2)), o = bloom_tap(i.uv + t * float2(2, 2));
  float3 g0 = (d + e + j + k) * 0.25, g1 = (a + b + f + g) * 0.25, g2 = (b + c + g + h) * 0.25;
  float3 g3 = (f + g + m + n) * 0.25, g4 = (g + h + n + o) * 0.25;
  float w0 = 0.5, w1 = 0.125, w2 = 0.125, w3 = 0.125, w4 = 0.125;
  bool first = scene.camera.z > 0.5;
  if (first) {
    w0 /= 1.0 + bloom_luma(g0); w1 /= 1.0 + bloom_luma(g1); w2 /= 1.0 + bloom_luma(g2);
    w3 /= 1.0 + bloom_luma(g3); w4 /= 1.0 + bloom_luma(g4);
  }
  float3 sum = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / (w0 + w1 + w2 + w3 + w4);
  if (first) {
    float peak = max(sum.r, max(sum.g, sum.b));
    float knee = scene.camera.x * 0.5;
    float soft = clamp(peak - scene.camera.x + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-5);
    sum *= max(soft, peak - scene.camera.x) / max(peak, 1e-5);
  }
  return float4(sum, 1.0);
}

[shader("fragment")]
float4 bloom_up_fs(CopyOut i) : SV_Target {
  float2 t = scene.viewport.zw;
  float3 c = bloom_tap(i.uv) * 4.0;
  c += (bloom_tap(i.uv + float2(t.x, 0)) + bloom_tap(i.uv - float2(t.x, 0)) + bloom_tap(i.uv + float2(0, t.y)) + bloom_tap(i.uv - float2(0, t.y))) * 2.0;
  c += bloom_tap(i.uv + t) + bloom_tap(i.uv - t) + bloom_tap(i.uv + float2(t.x, -t.y)) + bloom_tap(i.uv + float2(-t.x, t.y));
  return float4(c * (scene.camera.y / 16.0), 0.0);
}

// ---------------------------------------------------------------------------
// Debug lines: 6 vertices each, a quad width pixels wide (with square caps)
// around the projected segment. Records: (a.xyz, width), (b.xyz, colour bits).

struct LineOut {
  float4 position : SV_Position;
  float4 color : TEXCOORD0; // premultiplied
};

[shader("vertex")]
LineOut line_vs(uint vertex_id : SV_VertexID) {
  uint line = vertex_id / 6u, corner = vertex_id % 6u;
  uint base = scene.info2.x + line * 2u;
  float4 r0 = frame[base], r1 = frame[base + 1u];
  float4 a = mul(scene.view_proj, float4(r0.xyz, 1.0));
  float4 b = mul(scene.view_proj, float4(r1.xyz, 1.0));
  // Clip to the near plane (reverse-Z: inside where z <= w).
  float da = a.w - a.z, db = b.w - b.z;
  LineOut o;
  o.color = float4(0.0);
  if (da < 0.0 && db < 0.0) {
    o.position = float4(2.0, 2.0, 2.0, 1.0); // wholly behind: off the screen
    return o;
  }
  if (da < 0.0) a = lerp(a, b, da / (da - db));
  if (db < 0.0) b = lerp(b, a, db / (db - da));
  a.w = max(a.w, 1e-6);
  b.w = max(b.w, 1e-6);
  float2 half_size = scene.viewport.xy * 0.5;
  float2 sa = a.xy / a.w * half_size, sb = b.xy / b.w * half_size;
  float2 d = sb - sa;
  d = dot(d, d) > 1e-8 ? normalize(d) : float2(1.0, 0.0);
  float2 side = float2(-d.y, d.x) * (r0.w * 0.5);
  float2 along = d * (r0.w * 0.5);
  bool end_b = corner == 2u || corner == 4u || corner == 5u;
  float s = (corner == 1u || corner == 2u || corner == 4u) ? 1.0 : -1.0;
  float4 p = end_b ? b : a;
  float2 offset = side * s + (end_b ? along : -along);
  p.xy += offset * scene.viewport.zw * 2.0 * p.w;
  o.position = p;
  float4 c = unpack_color(asuint(r1.w));
  o.color = float4(c.rgb * c.a, c.a);
  return o;
}

[shader("fragment")]
float4 line_fs(LineOut i) : SV_Target {
  return i.color;
}

// ---------------------------------------------------------------------------
// Ink (ek_render_mesh.c's ek_render3d_ink; mesh.bento's twin, which documents
// the uniform): normals_fs writes the opaque meshes' normal and view depth,
// ink_fs draws lines and contact shadows over the image.

[shader("fragment")]
float4 normals_fs(MeshOut i, bool front : SV_IsFrontFace) : SV_Target {
  float3 n = normalize(i.normal);
  if (!front) n = -n;
  float depth = dot(i.world - scene.camera.xyz, scene.forward.xyz);
  return float4(n, (i.tex_override & 0x40000000u) != 0u ? -depth : depth); // no shadow: lines, no contact shadows
}

float4 ink_normals(float2 uv) {
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.sky.w), uv, 0.0);
#else
  return env_map.SampleLevel(env_smp, uv, 0.0);
#endif
}

float4 ink_image(float2 uv) {
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.atlas.w), uv, 0.0);
#else
  return backdrop_map.SampleLevel(backdrop_smp, uv, 0.0);
#endif
}

float ink_inverse(float d) { return d > 0.0 ? 1.0 / d : 0.0; }

float ink_edge(float4 c, float4 a, float4 b) {
  if (c.w < 0.0 && a.w < 0.0 && b.w < 0.0) return 0.0; // inside a mesh casting no shadow: no lines across it
  float ic = ink_inverse(abs(c.w));
  float lap = abs(ink_inverse(abs(a.w)) + ink_inverse(abs(b.w)) - 2.0 * ic) / max(ic, 1e-6);
  float depth_edge = smoothstep(0.04, 0.12, lap);
  float turn = 0.0;
  if (a.w != 0.0 && b.w != 0.0) turn = max(1.0 - dot(c.xyz, a.xyz), 1.0 - dot(c.xyz, b.xyz));
  return max(depth_edge, smoothstep(0.25, 0.5, turn));
}

// Ambient occlusion: mesh.bento's ao_fs and ink_ao, which say how it works.
float3 ink_ray(float2 uv, float d) {
  float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
  float k = scene.ground.w > 0.5 ? 1.0 : d;
  return scene.forward.xyz * d + scene.sky.xyz * (ndc.x * k) + scene.ground.xyz * (ndc.y * k);
}

[shader("fragment")]
float4 ao_fs(CopyOut i) : SV_Target {
  float2 full = scene.atlas.xy;
  float2 uv = (floor(i.uv * full) + 0.5) / full;
  float4 c = ink_normals(uv);
  float depth = abs(c.w);
  bool ortho = scene.ground.w > 0.5;
  float radius = scene.camera.w;
  float up = length(scene.ground.xyz) * (ortho ? 1.0 : max(depth, 1e-4));
  float reach = min(radius / up * 0.5, 0.25);
  float pixels = reach * full.y;
  float open = 1.0;
  if (depth > 0.0 && pixels > 1.5) {
    float3 p = ink_ray(uv, depth);
    float3 v = ortho ? -scene.forward.xyz : -normalize(p);
    p += v * (depth * 0.0015);
    float3 right = normalize(scene.sky.xyz), above = normalize(scene.ground.xyz);
    float2 cell = floor(i.uv * scene.viewport.xy);
    float2 m = cell - 4.0 * floor(cell * 0.25);
    float turn = frac((m.x * 5.0 + m.y * 4.0) / 16.0 + m.y * 0.4375);
    float shift = frac((m.x * 7.0 + m.y * 3.0) / 16.0 + 0.03125);
    float sum = 0.0;
    for (float k = 0.0; k < 2.0; k += 1.0) {
      float phi = (k + turn) * 1.5707963;
      float2 dir = float2(cos(phi), sin(phi));
      float3 slice = right * dir.x + above * dir.y;
      float3 along = slice - v * dot(slice, v);
      float3 axis = normalize(cross(along, v));
      float3 flat_n = c.xyz - axis * dot(c.xyz, axis);
      float len = max(length(flat_n), 1e-4);
      float lean = clamp(dot(flat_n, v) / len, -1.0, 1.0);
      float n = dot(along, flat_n) < 0.0 ? -acos(lean) : acos(lean);
      float low0 = cos(n - 1.5707963), low1 = cos(n + 1.5707963);
      float h0 = low0, h1 = low1;
      float2 stride = float2(dir.x * full.y / full.x, -dir.y) * reach;
      for (float s = 0.0; s < 4.0; s += 1.0) {
        float t = (s + shift) / 4.0;
        float2 away = stride * max(t * t, 1.0 / pixels);
        for (float side = 0.0; side < 2.0; side += 1.0) {
          float2 q = side < 0.5 ? uv + away : uv - away;
          if (q.x > 0.0 && q.x < 1.0 && q.y > 0.0 && q.y < 1.0) {
            q = (floor(q * full) + 0.5) / full;
            float seen = abs(ink_normals(q).w);
            if (seen > 0.0) {
              float3 to = ink_ray(q, seen) - p;
              float dist = max(length(to), 1e-5);
              float weight = saturate((1.0 - dist / radius) * 2.0);
              float cosine = dot(to, v) / dist;
              if (side < 0.5) h1 = max(h1, lerp(low1, cosine, weight));
              else h0 = max(h0, lerp(low0, cosine, weight));
            }
          }
        }
      }
      float a0 = n + max(-acos(clamp(h0, -1.0, 1.0)) - n, -1.5707963);
      float a1 = n + min(acos(clamp(h1, -1.0, 1.0)) - n, 1.5707963);
      sum += len * 0.25 * (2.0 * lean + 2.0 * (a0 + a1) * sin(n) - cos(2.0 * a0 - n) - cos(2.0 * a1 - n));
    }
    open = lerp(1.0, saturate(sum * 0.5), saturate((pixels - 1.5) * 0.5));
  }
  return float4(open, depth, 0.0, 1.0);
}

float4 ink_ao_texel(float2 uv) {
#ifdef EK_BINDLESS
  return sample_level(asuint(scene.fog.w), uv, 0.0);
#else
  return tex0.SampleLevel(smp0, uv, 0.0);
#endif
}

float ink_ao(float2 uv, float4 c) {
  float2 size = scene.fog.yz;
  float d = abs(c.w);
  float plane = dot(c.xyz, ink_ray(uv, d)), slope = dot(c.xyz, scene.forward.xyz);
  float2 base = floor(uv * size - 1.5);
  float sum = 0.0, total = 0.0;
  for (float k = 0.0; k < 16.0; k += 1.0) {
    float y = floor(k * 0.25);
    float2 q = (base + float2(k - y * 4.0 + 0.5, y + 0.5)) / size;
    float4 t = ink_ao_texel(q);
    float ratio = d / max(t.y, 1e-4);
    if (scene.ground.w > 0.5) {
      if (abs(slope) > 1e-3) ratio = (plane - dot(c.xyz, ink_ray(q, 0.0))) / slope / max(t.y, 1e-4);
    } else if (abs(plane) > 1e-5 * d) {
      ratio = plane / (dot(c.xyz, ink_ray(q, 1.0)) * max(t.y, 1e-4));
    }
    float weight = saturate(1.0 - abs(ratio - 1.0) * 40.0) + 1e-4;
    if (t.y > 0.0) { sum += t.x * weight; total += weight; }
  }
  return total > 0.0 ? sum / total : 1.0;
}

[shader("fragment")]
float4 ink_fs(CopyOut i) : SV_Target {
  float2 size = scene.viewport.xy, texel = scene.viewport.zw;
  float2 uv = (floor(i.uv * size) + 0.5) * texel;
  float4 color = ink_image(uv);
  float4 c = ink_normals(uv);

  float shade = 1.0;
  float strength = scene.forward.w;
  if (strength > 0.0 && c.w > 0.0) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float k = scene.ground.w > 0.5 ? 1.0 : c.w;
    float3 world = scene.camera.xyz + scene.forward.xyz * c.w + scene.sky.xyz * (ndc.x * k) + scene.ground.xyz * (ndc.y * k);
    float3 sun = scene.atlas.xyz;
    if (dot(c.xyz, sun) > 0.0) {
      float reach = scene.splits.w;
      float3 start = world + c.xyz * (0.002 * c.w + 0.01);
      float4 c0 = mul(scene.view_proj, float4(start, 1.0));
      float4 c1 = mul(scene.view_proj, float4(start + sun * reach, 1.0));
      float d0 = dot(start - scene.camera.xyz, scene.forward.xyz);
      float d1 = d0 + dot(sun, scene.forward.xyz) * reach;
      float2 p0 = c0.xy / max(c0.w, 1e-4), p1 = c1.xy / max(c1.w, 1e-4);
      float steps = clamp(ceil(length((p1 - p0) * size * 0.5) * 0.25), 2.0, 12.0);
      float jitter = frac(sin(dot(uv * size, float2(12.9898, 78.233))) * 43758.547);
      float hit = 0.0;
      for (float s = 0.0; s < steps; s += 1.0) {
        float t = (s + jitter) / steps;
        float4 clip = lerp(c0, c1, t);
        if (clip.w > 0.0) {
          float2 quv = float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
          if (quv.x > 0.0 && quv.x < 1.0 && quv.y > 0.0 && quv.y < 1.0) {
            float seen = ink_normals(quv).w;
            float dq = d0 + (d1 - d0) * t;
            float behind = dq - seen;
            if (seen > 0.0 && behind > 0.003 * dq && behind < reach * 2.0) hit = max(hit, 1.0 - t * t);
          }
        }
      }
      shade = 1.0 - strength * hit;
    }
  }

  float ink = 0.0;
  float width = scene.camera.w;
  if (width > 0.0) {
    float r = max(round(width * 0.5), 1.0);
    float2 dx = float2(texel.x * r, 0.0), dy = float2(0.0, texel.y * r);
    float4 l = ink_normals(uv - dx), rr = ink_normals(uv + dx), u = ink_normals(uv - dy), d = ink_normals(uv + dy);
    float4 ul = ink_normals(uv - dx - dy), dr = ink_normals(uv + dx + dy), ur = ink_normals(uv + dx - dy), dl = ink_normals(uv - dx + dy);
    if (c.w != 0.0 || l.w != 0.0 || rr.w != 0.0 || u.w != 0.0 || d.w != 0.0) {
      float e = max(max(ink_edge(c, l, rr), ink_edge(c, u, d)), max(ink_edge(c, ul, dr), ink_edge(c, ur, dl)));
      float near_d = c.w != 0.0 ? abs(c.w) : max(max(abs(l.w), abs(rr.w)), max(abs(u.w), abs(d.w)));
      ink = e * saturate(1.5 - near_d * 0.012) * (float(scene.info.x) / 255.0);
    }
  }
  if (scene.fog.x > 0.0 && c.w != 0.0) shade *= pow(ink_ao(uv, c), scene.fog.x);
  return float4(lerp(color.xyz * shade, scene.splits.xyz, ink), color.w);
}
