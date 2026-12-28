// The 2D renderer's sprites (ek/render/ek_render.c): one instance per quad,
// six vertices each. Lanes write sprites straight into the frame's transient
// memory while the game records; a batch draws a run of the frame's index
// list, each index naming a sprite there (low 21 bits) and the batch's
// texture slot it samples (top 3 bits). Sorting reorders indices, never
// sprites. Built with EK_BINDLESS (Vulkan with descriptor indexing) the top
// 11 bits are the sprite's class instead, and the batch's class table in
// frame memory gives the class's texture and sampler: any number of textures
// in one batch.
//
// Colours arrive as sRGB bytes with straight alpha (as the API takes them)
// and become linear and premultiplied here; textures hold premultiplied
// texels, so sampling, tinting and premultiplied blending compose.
// Untextured shapes sample a 1x1 white texture.
#include "ek_shared.slang"

// Must match ek_render_batch_uniform_t: one per batch.
struct Batch {
  float4 m0;          // camera, first row: x' = m0.x * x + m0.y * y + m0.z
  float4 m1;          // second row
  float2 target_size; // pixels
  uint base;          // the batch's first index in the storage binding (which starts 256-byte aligned)
  uint classes;       // EK_BINDLESS: the class table's first word in frame memory
  uint blocks;        // the block table's first word
};

// Must match ek_render_sprite_t (48 bytes). Compact: a parallelogram, corner
// 0 and the edges to corners 1 and 3 (corner 2 is their sum), uv as unorm16.
// With WIDE in the kind, data names a second record in the same buffer
// (ek_render_wide_t): corner 2, uv as floats, and the sprite's data and extra.
struct Sprite {
  uint4 a; // corner 0 (xy), corner 1 - corner 0 (zw): f32 bits
  uint4 b; // corner 3 - corner 0 (xy, f32 bits), u0 | v0 << 16, u1 | v1 << 16 (unorm16)
  uint4 c; // x: colour, RGBA bytes (r lowest), sRGB, straight alpha; y: kind (below) | WIDE; z: kind data;
           // w: fields' effects (outline | weight << 8 | softness << 16; ek_render_field_effects)
};
static const uint WIDE = 0x100u;
// Bits 16 to 23 of the kind word: a glyph's contrast (ek_render_kind_text).
static const uint SLUG_FRAME = 0x200u; // the Slug record is in frame memory (data: its word offset there)

EK_UNIFORM(Batch) batch;
EK_STORAGE(uint) indices;
EK_FRAME_STORAGE(uint4) sprites;
EK_GLOBAL_STORAGE(uint) glyphs; // Slug glyph records (ek/text/ek_slug.c)
#if defined(EK_BINDLESS)
EK_BINDLESS_TEXTURE_ARRAY textures[EK_BINDLESS_TEXTURES];
EK_BINDLESS_SAMPLER_ARRAY samplers[EK_BINDLESS_SAMPLERS];
#else
EK_TEXTURE(0) tex0;
EK_TEXTURE(1) tex1;
EK_TEXTURE(2) tex2;
EK_TEXTURE(3) tex3;
EK_TEXTURE(4) tex4;
EK_TEXTURE(5) tex5;
EK_TEXTURE(6) tex6;
EK_TEXTURE(7) tex7;
EK_SAMPLER(0) smp0;
EK_SAMPLER(1) smp1;
EK_SAMPLER(2) smp2;
EK_SAMPLER(3) smp3;
EK_SAMPLER(4) smp4;
EK_SAMPLER(5) smp5;
EK_SAMPLER(6) smp6;
EK_SAMPLER(7) smp7;
#endif

struct VertexOut {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : COLOR;
  nointerpolation uint slot : SLOT;
  nointerpolation uint kind : KIND;
  nointerpolation uint data : DATA;
  nointerpolation uint extra : EXTRA;
  nointerpolation float4 outline : OUTLINE; // fields: the outline's colour, linear, premultiplied
  // Slug and fields: uv per target pixel along the target's x (xy) and y
  // (zw). The quad is affine, so this is exact and constant (no derivatives in
  // control flow that varies per sprite, which WGSL forbids).
  nointerpolation float4 em_per_px : JACOBIAN;
  nointerpolation uint frame : FRAMEDATA; // bit 0 Slug: the record is in frame memory; bits 8 to 15 a glyph's contrast
};

// Sprite kinds (ek_render_kind_t).
static const uint KIND_TEXTURE = 0;  // premultiplied texels, tinted; data: the texture's size when it has mipmaps (width | height << 16), else 0
static const uint KIND_COVERAGE = 1; // glyph coverage in red: the colour, that much
static const uint KIND_SLUG = 2;     // a glyph's curves, evaluated here: uv are ems, data its record
static const uint KIND_SDF = 3;      // a distance field in red: 0.5 on the edge
static const uint KIND_MTSDF = 4;    // the median of red, green and blue is the distance
static const uint KIND_SHAPE = 5;    // an analytic shape: data names its two parameter records (Shape)
static const uint KIND_STROKE = 6;   // a run of a polyline: the same records, points in frame memory
static const uint KIND_SCENE = 8;    // a 3D scene's HDR image (premultiplied, linear), tonemapped; data: the exposure's bits
static const uint KIND_BLUR = 7;     // the renderer's blurs: data 0/1 a Gaussian pass along x/y (extra: the tap step in uv), 2 the result in a rounded rect (extra: its record)
// Distance fields span FIELD_RANGE field texels on atlas pages of PAGE_SIZE
// (EK_FIELD_RANGE and EK_ATLAS_PAGE_SIZE in ek/text/ek_text.h).
static const float FIELD_RANGE = 16.0;
static const float PAGE_SIZE = 1024.0;

float4 unpack_color(uint c) {
  float4 straight = float4(float(c & 0xFFu), float((c >> 8) & 0xFFu), float((c >> 16) & 0xFFu), float(c >> 24)) / 255.0;
  return straight;
}

float3 srgb_to_linear(float3 c) {
  float3 lo = c / 12.92;
  float3 hi = pow((c + 0.055) / 1.055, float3(2.4));
  return float3(c.x <= 0.04045 ? lo.x : hi.x, c.y <= 0.04045 ? lo.y : hi.y, c.z <= 0.04045 ? lo.z : hi.z);
}

// Word w of frame memory.
uint frame_word(uint w) {
  return sprites[w >> 2][w & 3u];
}

// The 48-byte record at slot (a wide sprite's, a shape's, a stroke's points').
Sprite record(uint slot) {
  Sprite s;
  s.a = sprites[slot * 3u];
  s.b = sprites[slot * 3u + 1u];
  s.c = sprites[slot * 3u + 2u];
  return s;
}

// The sprite an index names (block << 10 | its place there), in the form its block holds (EK_RENDER_FORM_*): in full,
// or what it has of its own and where a full one is (look) that has the rest.
Sprite read_sprite(uint slot) {
  uint block = frame_word(batch.blocks + (slot >> 10));
  uint form = block >> 30;
  uint base = block & 0x3FFFFFFFu, i = slot & 1023u;
  uint at = base + i * (form == 0u ? 1u : form);
  Sprite s;
  s.a = sprites[at];
  if (form < 2u) { // small: place, colour, look; spun: the look turned, its cosine and sine after the block's 1024 places
    uint look = s.a.w, color = s.a.z;
    s.a = uint4(s.a.xy, sprites[look].zw);
    s.b = sprites[look + 1u];
    s.c = uint4(color, sprites[look + 2u].yzw);
    if (form == 0u) {
      uint4 pair = sprites[base + 1024u + (i >> 1)];
      float2 turn = asfloat((i & 1u) == 0u ? pair.xy : pair.zw);
      float w = asfloat(s.a.z), h = asfloat(s.b.y);
      s.a.zw = asuint(turn * w);
      s.b.xy = asuint(float2(-turn.y, turn.x) * h);
    }
  } else if (form == 2u) { // loose: place, edges, colour, look
    uint4 t = sprites[at + 1u];
    s.b = uint4(t.xy, sprites[t.w + 1u].zw);
    s.c = uint4(t.z, sprites[t.w + 2u].yzw);
  } else {
    s.b = sprites[at + 1u];
    s.c = sprites[at + 2u];
  }
  return s;
}

[shader("vertex")]
VertexOut vertex_main(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
  uint index = indices[batch.base + instance_id];
  Sprite s = read_sprite(index & 0x1FFFFFu);
  float2 p0 = asfloat(s.a.xy), p1 = p0 + asfloat(s.a.zw), p3 = p0 + asfloat(s.b.xy);
  float2 p2 = p1 + asfloat(s.b.xy);
  // v / 65536, and 65535 is exactly 1 (ek_render_sprite_pro).
  float4 raw = float4(float(s.b.z & 0xFFFFu), float(s.b.z >> 16), float(s.b.w & 0xFFFFu), float(s.b.w >> 16));
  float4 suv = raw / 65536.0;
  suv = float4(raw.x == 65535.0 ? 1.0 : suv.x, raw.y == 65535.0 ? 1.0 : suv.y, raw.z == 65535.0 ? 1.0 : suv.z, raw.w == 65535.0 ? 1.0 : suv.w);
  uint kind = s.c.y & 0xFFu, data = s.c.z, extra = s.c.w;
  if ((s.c.y & WIDE) != 0u) {
    Sprite w = record(s.c.z);
    p2 = asfloat(w.a.xy);
    suv = float4(asfloat(w.a.zw), asfloat(w.b.xy));
    data = w.b.z;
    extra = w.b.w;
  }
  // Two triangles: 0 1 2 and 0 2 3.
  uint corner = vertex_id < 3 ? vertex_id : (vertex_id == 3 ? 0 : vertex_id - 2);
  float2 p = corner == 0 ? p0 : corner == 1 ? p1 : corner == 2 ? p2 : p3;
  // uv: corner 0 (u0, v0), 1 (u1, v0), 2 (u1, v1), 3 (u0, v1).
  float2 uv = float2(corner == 1 || corner == 2 ? suv.z : suv.x, corner >= 2 ? suv.w : suv.y);
  float2 q = float2(dot(batch.m0.xy, p) + batch.m0.z, dot(batch.m1.xy, p) + batch.m1.z);
  uint c = s.c.x;
  float4 straight = float4(float(c & 0xFFu), float((c >> 8) & 0xFFu), float((c >> 16) & 0xFFu), float(c >> 24)) / 255.0;
  VertexOut o;
  o.position = ek_screen_to_clip(q, batch.target_size);
  o.uv = uv;
  o.color = float4(srgb_to_linear(straight.rgb) * straight.a, straight.a);
#if defined(EK_BINDLESS)
  o.slot = frame_word(batch.classes + (index >> 21)); // the class's texture | sampler << 16
#else
  o.slot = index >> 29;
#endif
  o.kind = kind;
  o.data = data;
  o.extra = extra;
  float4 oc = unpack_color(data);
  o.outline = float4(srgb_to_linear(oc.rgb) * oc.a, oc.a);
  o.em_per_px = float4(0.0);
  o.frame = ((s.c.y & SLUG_FRAME) != 0u ? 1u : 0u) | ((s.c.y >> 8) & 0xFF00u);
  if (kind == KIND_TEXTURE) o.extra = 0u; // the mip level's bits
  if (kind >= KIND_SLUG || (kind == KIND_TEXTURE && data != 0u)) {
    // uv = E * Q^-1, from the edges on the target (Q) and in uv (E): the
    // camera is linear, so only the edges matter.
    float2 e1 = asfloat(s.a.zw), e3 = asfloat(s.b.xy);
    float2 a = float2(dot(batch.m0.xy, e1), dot(batch.m1.xy, e1)), b = float2(dot(batch.m0.xy, e3), dot(batch.m1.xy, e3));
    float det = a.x * b.y - a.y * b.x;
    float inv = abs(det) > 1e-12 ? 1.0 / det : 0.0;
    float2 ea = float2(suv.z - suv.x, 0.0), eb = float2(0.0, suv.w - suv.y);
    // Q^-1 = [b.y -b.x; -a.y a.x] / det; its columns map target x and y steps.
    o.em_per_px = float4((ea * b.y - eb * a.y) * inv, (eb * a.x - ea * b.x) * inv);
    if (kind == KIND_TEXTURE) {
      float2 size = float2(float(data & 0xFFFFu), float(data >> 16));
      float2 tx = o.em_per_px.xy * size, ty = o.em_per_px.zw * size;
      o.extra = asuint(max(0.5 * log2(max(max(dot(tx, tx), dot(ty, ty)), 1e-12)), 0.0));
    }
  }
  return o;
}

// Slug records live in the global buffer (glyphs, persistent paths) or in
// frame memory (paths made this frame).
uint slug_word(bool frame, uint i) {
  return frame ? frame_word(i) : glyphs[i];
}

// Slug (Lengyel 2017), as ek_slug_coverage in ek/text/ek_slug.c does it.
uint slug_root_code(float y1, float y2, float y3) {
  uint shift = (y1 > 0.0 ? 2u : 0u) | (y2 > 0.0 ? 4u : 0u) | (y3 > 0.0 ? 8u : 0u);
  return (0x2E74u >> shift) & 3u;
}

float2 slug_solve(float ay, float by, float cy, float ax, float bx, float cx) {
  float t1, t2;
  float disc = by * by - ay * cy;
  if (abs(ay) < 1.0 / 65536.0) {
    t1 = cy / (2.0 * by);
    t2 = t1;
  } else if (disc <= 0.0) { // between the control point and the curve: a double root, which cancels
    t1 = by / ay;
    t2 = t1;
  } else {
    float d = sqrt(disc);
    float q = by >= 0.0 ? by + d : by - d;
    float near = q != 0.0 ? cy / q : 0.0, far = q / ay;
    t1 = by >= 0.0 ? near : far;
    t2 = by >= 0.0 ? far : near;
  }
  return float2((ax * t1 - 2.0 * bx) * t1 + cx, (ax * t2 - 2.0 * bx) * t2 + cx);
}

// Even-odd: a (fractional) winding number folds to its distance from the
// nearest even number.
float even_odd(float w) {
  return abs(w - 2.0 * floor(w * 0.5 + 0.5));
}

float slug_coverage(bool frame, uint g, float2 em, float2 ppe, bool eo) {
  uint hbands = slug_word(frame, g) & 0xFFFFu, vbands = slug_word(frame, g) >> 16;
  int hb = clamp(int(floor(em.y * asfloat(slug_word(frame, g + 1)) + asfloat(slug_word(frame, g + 2)))), 0, int(hbands) - 1);
  int vb = clamp(int(floor(em.x * asfloat(slug_word(frame, g + 3)) + asfloat(slug_word(frame, g + 4)))), 0, int(vbands) - 1);
  uint curves = g + slug_word(frame, g + 5);
  float cov[2] = { 0.0, 0.0 };
  float wgt[2] = { 0.0, 0.0 };
  for (uint axis = 0; axis < 2; axis++) {
    uint header = slug_word(frame, g + 6 + (axis == 1 ? hbands + uint(vb) : uint(hb)));
    uint count = header & 0xFFFFu, list = g + (header >> 16);
    float ppa = axis == 1 ? ppe.y : ppe.x;
    float sign = axis == 1 ? -1.0 : 1.0;
    for (uint k = 0; k < count; k++) {
      uint c = curves + 6 * slug_word(frame, list + k);
      float2 p0 = float2(asfloat(slug_word(frame, c)), asfloat(slug_word(frame, c + 1))) - em;
      float2 p1 = float2(asfloat(slug_word(frame, c + 2)), asfloat(slug_word(frame, c + 3))) - em;
      float2 p2 = float2(asfloat(slug_word(frame, c + 4)), asfloat(slug_word(frame, c + 5))) - em;
      if (axis == 1) { // the vertical ray: along is y
        p0 = p0.yx;
        p1 = p1.yx;
        p2 = p2.yx;
      }
      if (max(p0.x, max(p1.x, p2.x)) * ppa < -0.5) break; // this and every later curve is behind
      uint code = slug_root_code(p0.y, p1.y, p2.y);
      if (code == 0u) continue;
      float2 r = slug_solve(p0.y - 2.0 * p1.y + p2.y, p0.y - p1.y, p0.y, p0.x - 2.0 * p1.x + p2.x, p0.x - p1.x, p0.x) * ppa;
      if ((code & 1u) != 0u) {
        cov[axis] += sign * saturate(r.x + 0.5);
        wgt[axis] = max(wgt[axis], saturate(1.0 - abs(r.x) * 2.0));
      }
      if ((code & 2u) != 0u) {
        cov[axis] -= sign * saturate(r.y + 0.5);
        wgt[axis] = max(wgt[axis], saturate(1.0 - abs(r.y) * 2.0));
      }
    }
  }
  if (eo) {
    cov[0] = even_odd(cov[0]);
    cov[1] = even_odd(cov[1]);
  }
  float c = abs(cov[0] * wgt[0] + cov[1] * wgt[1]) / max(wgt[0] + wgt[1], 1.0 / 65536.0);
  c = max(c, min(abs(cov[0]), abs(cov[1])));
  return saturate(c);
}

// Blending in linear light thins dark text: half-covered pixels of black on
// white come out lighter than the eye's middle. The coverage grows by the
// contrast the text's colour asks for (0 for light text).
float text_contrast(float c, uint frame) {
  float k = float((frame >> 8) & 0xFFu) / 100.0;
  return min(c + k * c * (1.0 - c), 1.0);
}

// ---------------------------------------------------------------------------
// Vector shapes (ek/render/ek_render.h: ek_render_shape_t, two records):
//   A.a: type | flags << 8, thickness, softness, colour 2
//   A.b: the quad's origin and extent in local coordinates
//   A.c: the gradient's line (t = g.x x + g.y y + g.z) or centre (g.xy) and 1 / radius (g.z)
//   B.a, B.b: the geometry; B.c: corner colours 3 and 4, dash, gap
// Strokes keep the same layout: B.a is the points' slot, their count, the
// run's first segment and its length; B.b.x the dash phase, B.b.y the miter
// limit (in half widths).
static const uint SHAPE_BOX = 0;
static const uint SHAPE_ELLIPSE = 1;
static const uint SHAPE_RING = 2;
static const uint SHAPE_SEGMENT = 3;
static const uint SHAPE_TRIANGLE = 4;
static const uint SHAPE_NGON = 5;
static const uint F_ALIASED = 1u;
static const uint F_GRADIENT = 6u; // (flags & F_GRADIENT) >> 1: 1 linear, 2 radial, 3 corners
static const uint F_CAP = 24u;     // (flags & F_CAP) >> 3: 0 round, 1 butt, 2 square
static const uint F_DASHED = 32u;
static const uint F_CLOSED = 64u;
static const uint F_JOIN = 384u;    // (flags & F_JOIN) >> 7: 0 round, 1 miter, 2 bevel
static const uint F_TEXTURED = 512u;
static const float PI = 3.14159265;

float mod_pos(float x, float y) {
  return x - y * floor(x / y);
}

// The distance from p to the region o past a line's end, at across from its
// axis, by cap: round, butt (flat at the end), square (flat half a width on).
float cap_distance(float o, float across, float hw, uint cap) {
  if (cap == 0u) return length(float2(o, across)) - hw;
  float2 q = float2(cap == 2u ? o - hw : o, across - hw);
  return length(max(q, float2(0.0))) + min(max(q.x, q.y), 0.0);
}

// A segment hw thick each side: the signed distance, and where along it the
// closest point is (for dashes).
float segment_distance(float2 p, float2 a, float2 b, float hw, uint cap_a, uint cap_b, out float along, out float across) {
  float2 ba = b - a;
  float len = length(ba);
  float2 dir = len > 0.0 ? ba / len : float2(1.0, 0.0);
  float2 pa = p - a;
  float t = dot(pa, dir);
  across = abs(dir.x * pa.y - dir.y * pa.x);
  along = clamp(t, 0.0, len);
  if (t < 0.0) return cap_distance(-t, across, hw, cap_a);
  if (t > len) return cap_distance(t - len, across, hw, cap_b);
  return across - hw;
}

// Dashes: at arc length s, the distance to the nearest dash (dashes take the line's cap).
float dash_distance(float s, float dash, float gap, float across, float hw, uint cap) {
  float period = dash + gap;
  float m = mod_pos(s, period);
  float e = m < dash ? -min(m, dash - m) : min(m - dash, period - m);
  return e > 0.0 ? cap_distance(e, across, hw, cap) : across - hw;
}

float triangle_distance(float2 p, float2 p0, float2 p1, float2 p2) {
  // Inigo Quilez, sdTriangle
  float2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
  float2 v0 = p - p0, v1 = p - p1, v2 = p - p2;
  float2 pq0 = v0 - e0 * saturate(dot(v0, e0) / dot(e0, e0));
  float2 pq1 = v1 - e1 * saturate(dot(v1, e1) / dot(e1, e1));
  float2 pq2 = v2 - e2 * saturate(dot(v2, e2) / dot(e2, e2));
  float s = sign(e0.x * e2.y - e0.y * e2.x);
  float2 d = min(min(float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
                     float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
                 float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
  return -sqrt(d.x) * sign(d.y);
}

float shape_distance(uint type, uint flags, float2 p, Sprite A, Sprite B) {
  float4 g0 = asfloat(B.a), g1 = asfloat(B.b);
  if (type == SHAPE_BOX) {
    // Inigo Quilez, sdRoundedBox, with y down: radii top left, top right, bottom right, bottom left.
    float r = p.x > 0.0 ? (p.y > 0.0 ? g1.x : g0.w) : (p.y > 0.0 ? g1.y : g0.z);
    r = min(r, min(g0.x, g0.y));
    float2 q = abs(p) - g0.xy + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0))) - r;
  }
  if (type == SHAPE_ELLIPSE) {
    float2 ab = max(g0.xy, float2(1e-6));
    if (ab.x == ab.y) return length(p) - ab.x;
    // The implicit function over its gradient: exact on the edge, which is what coverage needs.
    float k0 = length(p / ab), k1 = length(p / (ab * ab));
    return k1 > 0.0 ? k0 * (k0 - 1.0) / k1 : -min(ab.x, ab.y);
  }
  if (type == SHAPE_RING) {
    float d = abs(length(p) - 0.5 * (g0.x + g0.y)) - 0.5 * (g0.y - g0.x);
    float span = g0.w - g0.z;
    if (span < 2.0 * PI - 1e-4) {
      // Turn the wedge to face +y, then Inigo Quilez's sdPie edge.
      float m = 0.5 * (g0.z + g0.w), h = 0.5 * span;
      float c = cos(0.5 * PI - m), s = sin(0.5 * PI - m);
      float2 q = float2(c * p.x - s * p.y, s * p.x + c * p.y);
      q.x = abs(q.x);
      float2 cs = float2(sin(h), cos(h));
      float edge = length(q - cs * max(dot(q, cs), 0.0)) * (cs.y * q.x - cs.x * q.y > 0.0 ? 1.0 : -1.0);
      d = max(d, edge);
    }
    return d;
  }
  if (type == SHAPE_SEGMENT) {
    float hw = 0.5 * asfloat(A.a.y), along, across;
    uint cap = (flags & F_CAP) >> 3;
    float d = segment_distance(p, g0.xy, g0.zw, hw, cap, cap, along, across);
    if ((flags & F_DASHED) != 0u) d = max(d, dash_distance(along + asfloat(B.b.x), asfloat(B.c.z), asfloat(B.c.w), across, hw, cap));
    return d;
  }
  if (type == SHAPE_TRIANGLE) return triangle_distance(p, g0.xy, g0.zw, g1.xy);
  // SHAPE_NGON: Inigo Quilez, sdRegularPolygon (a vertex on +y: straight down on screen).
  float r = g0.x, n = max(g0.y, 3.0);
  float an = PI / n;
  float2 acs = float2(cos(an), sin(an));
  float bn = mod_pos(atan2(p.x, p.y), 2.0 * an) - an;
  float2 q = length(p) * float2(cos(bn), abs(sin(bn)));
  q -= r * acs;
  q.y += clamp(-q.y, 0.0, r * acs.y);
  return length(q) * sign(q.x);
}

float2 stroke_point(uint first, uint k) {
  return asfloat(sprites[first * 3u + k].xy);
}

float stroke_length(uint first, uint k) {
  return asfloat(sprites[first * 3u + k].z);
}

float2 stroke_dir(uint pts, uint a, uint b) {
  float2 d = stroke_point(pts, b) - stroke_point(pts, a);
  float len = length(d);
  return len > 0.0 ? d / len : float2(1.0, 0.0);
}

// A join's distance at v, between the segment coming in along da and the one
// going out along db, for a pixel past the first's end and before the
// second's start (the outer wedge): a miter (bevelled past the limit) or a
// bevel. Round joins never get here: the segments' own distance is round.
float join_distance(float2 p, float2 v, float2 da, float2 db, float hw, uint join, float limit) {
  float2 q = p - v;
  float2 na = float2(-da.y, da.x), nb = float2(-db.y, db.x);
  na *= dot(na, q) < 0.0 ? -1.0 : 1.0; // the side the pixel is on
  nb *= dot(nb, q) < 0.0 ? -1.0 : 1.0;
  float2 nm = na + nb;
  float lm = length(nm);
  if (lm < 1e-6) return length(q) - hw; // a full turn back: round
  nm /= lm;
  float c = dot(na, nm); // cos of half the angle between the normals
  float miter = max(dot(q, na), dot(q, nb)) - hw;
  float bevel = dot(q, nm) - hw * c;
  if (join == 1u && c * limit >= 1.0) return miter;
  return max(miter, bevel);
}

// The polyline's distance here, from the run's segments and their
// neighbours; a pixel whose nearest segment belongs to another run returns
// far away, so every pixel is drawn by one run (ties go to the lower segment).
float stroke_distance(uint flags, float2 p, Sprite A, Sprite B) {
  uint pts = B.a.x, count = B.a.y, first = B.a.z, run = B.a.w;
  bool closed = (flags & F_CLOSED) != 0u;
  int segs = int(closed ? count : count - 1u);
  float hw = 0.5 * asfloat(A.a.y);
  uint cap = (flags & F_CAP) >> 3;
  uint join = (flags & F_JOIN) >> 7;
  bool dashed = (flags & F_DASHED) != 0u;
  float phase = asfloat(B.b.x);
  float best = 1e30;
  int best_seg = -1;
  for (int k = -1; k <= int(run); k++) {
    int j = int(first) + k;
    if (closed) j = (j + segs) % segs;
    else if (j < 0 || j >= segs) continue;
    uint a = uint(j), b = (uint(j) + 1u) % count;
    uint ca = (!closed && j == 0) ? cap : 0u;
    uint cb = (!closed && j == segs - 1) ? cap : 0u;
    float along, across;
    float d = segment_distance(p, stroke_point(pts, a), stroke_point(pts, b), hw, ca, cb, along, across);
    if (dashed) d = max(d, dash_distance(stroke_length(pts, a) + along + phase, asfloat(B.c.z), asfloat(B.c.w), across, hw, cap));
    if (d < best || (d == best && j < best_seg)) {
      best = d;
      best_seg = j;
    }
  }
  int own = (best_seg - int(first) + segs) % segs;
  if (own >= int(run)) return 1e30;
  if (join != 0u && !dashed) {
    // Past an end of the winning segment that joins another: the join's shape.
    uint a = uint(best_seg), b = (a + 1u) % count;
    float2 pa = stroke_point(pts, a), pb = stroke_point(pts, b);
    float2 d = stroke_dir(pts, a, b);
    float t = dot(p - pa, d), len = length(pb - pa);
    bool has_next = closed || best_seg < segs - 1, has_prev = closed || best_seg > 0;
    float limit = asfloat(B.b.y);
    if (t > len && has_next) {
      best = join_distance(p, pb, d, stroke_dir(pts, b, (b + 1u) % count), hw, join, limit);
    } else if (t < 0.0 && has_prev) {
      uint prev = (a + count - 1u) % count;
      best = join_distance(p, pa, stroke_dir(pts, prev, a), d, hw, join, limit);
    }
  }
  return best;
}

// The level is explicit: an implicit-derivative sample may not sit in control
// flow that varies per sprite (WGSL rejects it). Textures without mipmaps
// only have level 0, whichever is asked for.
#if defined(EK_BINDLESS)
float4 sample_slot(uint slot, float2 uv, float level) {
  return textures[NonUniformResourceIndex(slot & 0xFFFFu)].SampleLevel(samplers[NonUniformResourceIndex(slot >> 16)], uv, level);
}

float2 slot_size(uint slot) {
  uint w = 1, h = 1;
  textures[NonUniformResourceIndex(slot & 0xFFFFu)].GetDimensions(w, h);
  return float2(float(w), float(h));
}
#else
float4 sample_slot(uint slot, float2 uv, float level) {
  switch (slot) {
    case 0: return tex0.SampleLevel(smp0, uv, level);
    case 1: return tex1.SampleLevel(smp1, uv, level);
    case 2: return tex2.SampleLevel(smp2, uv, level);
    case 3: return tex3.SampleLevel(smp3, uv, level);
    case 4: return tex4.SampleLevel(smp4, uv, level);
    case 5: return tex5.SampleLevel(smp5, uv, level);
    case 6: return tex6.SampleLevel(smp6, uv, level);
    default: return tex7.SampleLevel(smp7, uv, level);
  }
}

float2 slot_size(uint slot) {
  uint w = 1, h = 1;
  switch (slot) {
    case 0: tex0.GetDimensions(w, h); break;
    case 1: tex1.GetDimensions(w, h); break;
    case 2: tex2.GetDimensions(w, h); break;
    case 3: tex3.GetDimensions(w, h); break;
    case 4: tex4.GetDimensions(w, h); break;
    case 5: tex5.GetDimensions(w, h); break;
    case 6: tex6.GetDimensions(w, h); break;
    default: tex7.GetDimensions(w, h); break;
  }
  return float2(float(w), float(h));
}
#endif

// The mip level for steps of this many texels along the target's x and y.
float mip_level(float2 dx, float2 dy) {
  return max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-12)), 0.0);
}

float4 linear_color(uint c) {
  float4 s = unpack_color(c);
  return float4(srgb_to_linear(s.rgb) * s.a, s.a);
}

float4 shape_fragment(VertexOut i) {
  Sprite A = record(i.data), B = record(i.data + 1u);
  uint type = A.a.x & 0xFFu, flags = A.a.x >> 8;
  float thickness = asfloat(A.a.y), softness = asfloat(A.a.z);
  float2 origin = asfloat(A.b.xy), extent = asfloat(A.b.zw);
  float2 p = origin + i.uv * extent;
  // Local units per target pixel, from the quad's Jacobian.
  float lpp = 0.5 * (length(i.em_per_px.xy * extent) + length(i.em_per_px.zw * extent));
  float d;
  if (i.kind == KIND_STROKE) {
    d = stroke_distance(flags, p, A, B);
  } else {
    d = shape_distance(type, flags, p, A, B);
    if (thickness > 0.0 && type != SHAPE_SEGMENT) d = abs(d + 0.5 * thickness) - 0.5 * thickness; // inside the edge
  }
  float cover;
  if ((flags & F_ALIASED) != 0u && softness <= 1.0) { // a blur asked for still blurs
    cover = d <= 0.0 ? 1.0 : 0.0;
  } else {
    cover = saturate(0.5 - d / (lpp * max(softness, 1.0)));
  }
  float4 color = i.color;
  uint gradient = (flags & F_GRADIENT) >> 1;
  if ((flags & F_TEXTURED) != 0u) {
    float4 g = asfloat(A.c);
    float2 size = slot_size(i.slot);
    float level = mip_level(i.em_per_px.xy * extent * g.xy * size, i.em_per_px.zw * extent * g.xy * size);
    color = sample_slot(i.slot, p * g.xy + g.zw, level) * i.color;
  } else if (gradient != 0u) {
    float4 c2 = linear_color(A.a.w);
    float4 g = asfloat(A.c);
    if (gradient == 1u) {
      color = lerp(i.color, c2, saturate(dot(g.xy, p) + g.z));
    } else if (gradient == 2u) {
      color = lerp(i.color, c2, saturate(length(p - g.xy) * g.z));
    } else if (type == SHAPE_TRIANGLE) {
      float2 a = asfloat(B.a.xy), b = asfloat(B.a.zw), c = asfloat(B.b.xy);
      float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
      float wb = ((p.x - a.x) * (c.y - a.y) - (p.y - a.y) * (c.x - a.x)) / area;
      float wc = ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x)) / area;
      wb = saturate(wb);
      wc = saturate(wc);
      color = i.color * saturate(1.0 - wb - wc) + c2 * wb + linear_color(B.c.x) * wc;
    } else {
      // Corners of the box (or the quad): top left, top right, bottom right, bottom left.
      float2 half_size = asfloat(B.a.xy);
      float2 uv = type == SHAPE_BOX ? saturate(p / max(2.0 * half_size, float2(1e-6)) + 0.5) : i.uv;
      float4 top = lerp(i.color, c2, uv.x), bottom = lerp(linear_color(B.c.y), linear_color(B.c.x), uv.x);
      color = lerp(top, bottom, uv.y);
    }
  }
  return color * cover;
}

// A fill's paint (ek_render_paint_t) at p, in the record's space.
float4 paint_color(Sprite P, float2 p, uint slot, float4 em_per_px) {
  uint flags = P.a.x, kind = flags & 3u;
  float3 r0 = asfloat(P.a.yzw), r1 = asfloat(P.b.xyz);
  float2 q = float2(dot(r0.xy, p) + r0.z, dot(r1.xy, p) + r1.z);
  if (kind == 3u) {
    float2 size = slot_size(slot);
    float2 dx = float2(dot(r0.xy, em_per_px.xy), dot(r1.xy, em_per_px.xy)), dy = float2(dot(r0.xy, em_per_px.zw), dot(r1.xy, em_per_px.zw));
    return sample_slot(slot, q, mip_level(dx * size, dy * size));
  }
  float t = kind == 1u ? q.x : length(q);
  uint spread = (flags >> 8) & 3u;
  if (spread == 1u) t = 1.0 - abs(1.0 - mod_pos(t, 2.0));
  else if (spread == 2u) t = mod_pos(t, 1.0);
  t = saturate(t);
  uint n = clamp((flags >> 4) & 7u, 1u, 4u);
  uint4 cs = uint4(P.b.w, P.c.x, P.c.y, P.c.z);
  float4 st = float4(float(P.c.w & 0xFFu), float((P.c.w >> 8) & 0xFFu), float((P.c.w >> 16) & 0xFFu), float(P.c.w >> 24)) / 255.0;
  float4 color = linear_color(cs.x);
  for (uint k = 1u; k < n; k++) {
    if (t >= st[k - 1u]) {
      float w = saturate((t - st[k - 1u]) / max(st[k] - st[k - 1u], 1e-6));
      color = lerp(linear_color(cs[k - 1u]), linear_color(cs[k]), w);
    }
  }
  return color;
}

// Khronos PBR Neutral: base colours under 0.76 keep their value; brighter
// ones roll off towards white.
float3 pbr_neutral(float3 color) {
  const float start = 0.8 - 0.04;
  const float desaturation = 0.15;
  float x = min(color.r, min(color.g, color.b));
  float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
  color -= offset;
  float peak = max(color.r, max(color.g, color.b));
  if (peak < start) return color;
  const float d = 1.0 - start;
  float new_peak = 1.0 - d * d / (peak + d - start);
  color *= new_peak / peak;
  float g = 1.0 - 1.0 / (desaturation * (peak - new_peak) + 1.0);
  return lerp(color, float3(new_peak), g);
}

// A 3D scene's image (KIND_SCENE): its HDR texels tonemapped at the exposure (data's bits), premultiplied.
float4 scene_color(VertexOut i) {
  float4 hdr = sample_slot(i.slot, i.uv, 0.0);
  if (hdr.a <= 0.0) return float4(0.0);
  float3 c = pbr_neutral(max(hdr.rgb / hdr.a, float3(0.0)) * asfloat(i.data));
  // The colour grades it; extra (0..255) darkens its edges (the vignette).
  float edge = saturate((length(i.uv - 0.5) * 1.41421 - 0.3) / 0.7);
  c *= 1.0 - (float(i.extra & 255u) / 255.0) * edge * edge * (3.0 - 2.0 * edge);
  return float4(c * i.color.rgb, 1.0) * min(hdr.a, 1.0) * i.color.a;
}

// The same for batches of scene sprites alone (ek_render_scene_sprite): a small program for the full-screen draw.
[shader("fragment")]
float4 scene_main(VertexOut i) : SV_Target {
  // Reads kind, extra and frame so that slangc keeps them: it drops unused inputs, and validation then says
  // vertex_main's outputs at those locations have no input. A scene sprite's never add up to this.
  if (i.kind + i.extra + i.frame == 0xFFFFFFFFu) return float4(0.0);
  return scene_color(i);
}

// Batches of textures only (KIND_TEXTURE): the last line of fragment_main, at a width of its own.
[shader("fragment")]
float4 texture_main(VertexOut i) : SV_Target {
  if (i.kind + i.frame == 0xFFFFFFFFu) return float4(0.0); // as in scene_main
  return sample_slot(i.slot, i.uv, asfloat(i.extra)) * i.color;
}

[shader("fragment")]
float4 fragment_main(VertexOut i) : SV_Target {
  if (i.kind == KIND_SCENE) return scene_color(i);
  if (i.kind == KIND_SLUG) {
    // Pixels per em along each em axis: the pixel's width there. Its
    // footprint's box (|dx| + |dy|) would blur turned text to half again as
    // wide an edge; the length keeps every angle as sharp as upright.
    float2 ppe = 1.0 / max(float2(length(i.em_per_px.xz), length(i.em_per_px.yw)), float2(1e-9));
    // Solid: a quad wholly inside a cut fill (ek_render_fill_part_t), no curves to evaluate.
    float c = 1.0;
    if ((i.extra & 4u) == 0u) c = slug_coverage((i.frame & 1u) != 0u, i.data, i.uv, ppe, (i.extra & 2u) != 0u);
    c = text_contrast(c, i.frame);
    if ((i.extra & 1u) != 0u) c = c >= 0.5 ? 1.0 : 0.0; // hard edges
    uint paint = i.extra >> 3;
    float4 color = i.color;
    if (paint != 0u) color *= paint_color(record(paint - 1u), i.uv, i.slot, i.em_per_px);
    return color * c;
  }
  if (i.kind == KIND_SHAPE || i.kind == KIND_STROKE) {
    return shape_fragment(i);
  }
  if (i.kind == KIND_BLUR) {
    if (i.data < 2u) { // 13 taps, sigma 3 taps: about the radius each way
      float2 dir = i.data == 0u ? float2(1.0, 0.0) : float2(0.0, 1.0);
      float step = asfloat(i.extra);
      float4 acc = float4(0.0);
      float wsum = 0.0;
      for (int k = -6; k <= 6; k++) {
        float w = exp(-float(k * k) / 18.0);
        acc += sample_slot(i.slot, i.uv + dir * (step * float(k)), 0.0) * w;
        wsum += w;
      }
      return acc / wsum;
    }
    // The result inside a rounded rect: record a = radii (tl tr br bl), b.xy = size, c = the uv rect.
    Sprite rec = record(i.extra);
    float4 radii = asfloat(rec.a);
    float2 size = asfloat(rec.b.xy);
    float4 uvr = asfloat(rec.c);
    float2 t = (i.uv - uvr.xy) / max(uvr.zw - uvr.xy, float2(1e-6));
    float2 p = (t - 0.5) * size;
    float r = p.x > 0.0 ? (p.y > 0.0 ? radii.z : radii.y) : (p.y > 0.0 ? radii.w : radii.x);
    float2 h = size * 0.5;
    r = min(r, min(h.x, h.y));
    float2 q = abs(p) - h + r;
    float d = min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0))) - r;
    float cover = saturate(0.5 - d);
    float4 c = sample_slot(i.slot, i.uv, 0.0);
    return float4(c.rgb, 1.0) * cover;
  }
  float4 t = sample_slot(i.slot, i.uv, i.kind == KIND_TEXTURE ? asfloat(i.extra) : 0.0);
  if (i.kind == KIND_COVERAGE) return i.color * text_contrast(t.r, i.frame);
  if (i.kind >= KIND_SDF) {
    // Distances in field pixels, positive inside: the fill from the median
    // (MTSDF) or the field; outlines from the true distance (MTSDF's alpha),
    // which has no corner artifacts away from the edge.
    float fill = i.kind == KIND_SDF ? t.r : max(min(t.r, t.g), min(max(t.r, t.g), t.b));
    float body = i.kind == KIND_SDF ? t.r : t.a;
    // Target pixels per field pixel (msdfgen's screenPxRange / range), from the quad.
    float2 tex_per_px = (abs(i.em_per_px.xy) + abs(i.em_per_px.zw)) * PAGE_SIZE;
    float scale = max(0.5 * dot(float2(1.0), 1.0 / max(tex_per_px, float2(1e-6))), 1.0 / FIELD_RANGE);
    float outline = float(i.extra & 0xFFu) / 32.0;
    float weight = float(int((i.extra >> 8) & 0xFFu) - ((i.extra & 0x8000u) != 0u ? 256 : 0)) / 16.0;
    // A blur wider than the field's reach (FIELD_RANGE / 2 field pixels, less
    // what weight and outline already spend) would never fade out inside the
    // quad: cap it so alpha meets 0 at the field's last distance.
    float room = max(FIELD_RANGE * 0.5 - max(weight, 0.0) - outline, 0.25);
    float soft = min(1.0 + float((i.extra >> 16) & 0xFFu) / 16.0, max(2.0 * room * scale, 1.0));
    float df = ((fill - 0.5) * FIELD_RANGE + weight) * scale;
    float a_fill = text_contrast(saturate(df / soft + 0.5), i.frame);
    if (outline <= 0.0) return i.color * a_fill;
    float db = ((body - 0.5) * FIELD_RANGE + weight + outline) * scale;
    float a_body = max(saturate(db / soft + 0.5), a_fill);
    return i.color * a_fill + i.outline * (a_body - a_fill);
  }
  return t * i.color;
}
