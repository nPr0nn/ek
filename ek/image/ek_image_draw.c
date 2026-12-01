// Drawing images on images (ek_image.h), blended in linear light. The blend
// modes are W3C compositing's: where only one of the two is, it shows as it is.

const char *ek_image_blend_name(ek_image_blend_t blend) {
  const char *const names[EK_IMAGE_BLENDS] = { "Normal", "Replace", "Add", "Subtract", "Multiply", "Screen", "Overlay",
                                               "Darken", "Lighten", "Difference", "Erase", "Keep" };
  return (u32)blend < EK_IMAGE_BLENDS ? names[blend] : "?";
}

static inline f32 ek_image_mode(ek_image_blend_t blend, f32 b, f32 s) {
  switch (blend) {
    case EK_IMAGE_ADD: return EK_MIN(b + s, 1.0f);
    case EK_IMAGE_SUBTRACT: return EK_MAX(b - s, 0.0f);
    case EK_IMAGE_MULTIPLY: return b * s;
    case EK_IMAGE_SCREEN: return b + s - b * s;
    case EK_IMAGE_OVERLAY: return b < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    case EK_IMAGE_DARKEN: return EK_MIN(b, s);
    case EK_IMAGE_LIGHTEN: return EK_MAX(b, s);
    case EK_IMAGE_DIFFERENCE: return ek_absf(b - s);
    case EK_IMAGE_OVER:
    case EK_IMAGE_REPLACE:
    case EK_IMAGE_ERASE:
    case EK_IMAGE_KEEP:
    case EK_IMAGE_BLENDS:
    default: return s;
  }
}

// s (linear, premultiplied) onto p, as strongly as k (a mask, coverage: 0..1).
static inline void ek_image_blend(u8 *p, const f32 *s, ek_image_blend_t blend, f32 k) {
  f32 b[4], o[4];
  if (k <= 0.0f) return;
  switch (blend) {
    case EK_IMAGE_OVER:
      if (s[3] * k <= 0.0f) return;
      if (s[3] * k >= 1.0f) {
        ek_image_px_store(p, s);
        return;
      }
      ek_image_px_load(p, b);
      for (u32 i = 0; i < 4u; i++) o[i] = s[i] * k + b[i] * (1.0f - s[3] * k);
      break;
    case EK_IMAGE_REPLACE:
      ek_image_px_load(p, b);
      for (u32 i = 0; i < 4u; i++) o[i] = b[i] + (s[i] - b[i]) * k;
      break;
    case EK_IMAGE_ERASE:
      ek_image_px_load(p, b);
      for (u32 i = 0; i < 4u; i++) o[i] = b[i] * (1.0f - s[3] * k);
      break;
    case EK_IMAGE_KEEP:
      ek_image_px_load(p, b);
      for (u32 i = 0; i < 4u; i++) o[i] = b[i] * (1.0f + (s[3] - 1.0f) * k);
      break;
    case EK_IMAGE_ADD:
    case EK_IMAGE_SUBTRACT:
    case EK_IMAGE_MULTIPLY:
    case EK_IMAGE_SCREEN:
    case EK_IMAGE_OVERLAY:
    case EK_IMAGE_DARKEN:
    case EK_IMAGE_LIGHTEN:
    case EK_IMAGE_DIFFERENCE:
    case EK_IMAGE_BLENDS:
    default: {
      f32 as = s[3] * k;
      if (as <= 0.0f) return;
      ek_image_px_load(p, b);
      f32 ib = b[3] > 0.0f ? 1.0f / b[3] : 0.0f, is = 1.0f / s[3];
      for (u32 i = 0; i < 3u; i++) o[i] = s[i] * k * (1.0f - b[3]) + b[i] * (1.0f - as) + as * b[3] * ek_image_mode(blend, b[i] * ib, s[i] * is);
      o[3] = as + b[3] * (1.0f - as);
      break;
    }
  }
  ek_image_px_store(p, o);
}

void ek_image_fill_rect(ek_image_t target, ek_image_rect_t rect, ek_color_t color, ek_image_blend_t blend) {
  if (!ek_image_valid(target)) return;
  rect = ek_image_rect_clip(rect, ek_image_whole(target));
  f32 c[4];
  u8 bytes[4];
  ek_image_put(bytes, color);
  ek_image_px_load(bytes, c);
  for (s32 y = rect.y; y < rect.y + rect.height; y++) {
    u8 *p = ek_image_px(target, (u32)rect.x, (u32)y);
    if (blend == EK_IMAGE_REPLACE || (blend == EK_IMAGE_OVER && color.a == 255u)) {
      ek_image_fill_row(p, (u32)rect.width, color);
    } else {
      for (s32 x = 0; x < rect.width; x++) ek_image_blend(p + x * 4, c, blend, 1.0f);
    }
  }
}

typedef struct {
  ek_image_t target, image;
  ek_image_draw_t how;
  ek_image_rect_t src, area; // area: of the target, clipped
  f32 m[6];                  // target pixel to image pixel
  f32 tint[4], grow[2];
  u32 samples;               // a side, when shrunk
  bool exact;                // whole pixels: no filtering
  s32 dx, dy;
} ek_image_draw_ctx_t;

static void ek_image_draw_rows(void *ctx, u32 y0, u32 y1) {
  const ek_image_draw_ctx_t *c = ctx;
  for (u32 row = y0; row < y1; row++) {
    u32 y = (u32)c->area.y + row;
    u8 *p = ek_image_px(c->target, (u32)c->area.x, y);
    for (u32 i = 0; i < (u32)c->area.width; i++, p += 4) {
      u32 x = (u32)c->area.x + i;
      f32 k = c->how.mask.rgba ? (f32)ek_image_px(c->how.mask, x, y)[3] * (1.0f / 255.0f) : 1.0f, s[4] = { 0, 0, 0, 0 };
      if (k <= 0.0f) continue;
      if (c->exact) {
        ek_image_px_load(ek_image_px(c->image, (u32)((s32)x - c->dx), (u32)((s32)y - c->dy)), s);
      } else {
        u32 n = c->samples;
        f32 cover = 0.0f;
        for (u32 j = 0; j < n * n; j++) {
          f32 tx = (f32)x + ((f32)(j % n) + 0.5f) / (f32)n, ty = (f32)y + ((f32)(j / n) + 0.5f) / (f32)n, one[4];
          f32 sx = c->m[0] * tx + c->m[1] * ty + c->m[2], sy = c->m[3] * tx + c->m[4] * ty + c->m[5];
          if (c->how.nearest) {
            f32 fx = ek_floorf(sx), fy = ek_floorf(sy);
            if (fx < (f32)c->src.x || fy < (f32)c->src.y || fx >= (f32)(c->src.x + c->src.width) || fy >= (f32)(c->src.y + c->src.height)) continue;
            ek_image_px_load(ek_image_px(c->image, (u32)fx, (u32)fy), one);
          } else {
            // The edges' coverage, a target pixel (or sample) wide however large the image is drawn.
            f32 ex = EK_MIN(sx - (f32)c->src.x, (f32)(c->src.x + c->src.width) - sx) * c->grow[0] * (f32)n + 0.5f;
            f32 ey = EK_MIN(sy - (f32)c->src.y, (f32)(c->src.y + c->src.height) - sy) * c->grow[1] * (f32)n + 0.5f;
            f32 edge = EK_CLAMP(ex, 0.0f, 1.0f) * EK_CLAMP(ey, 0.0f, 1.0f);
            if (edge <= 0.0f) continue;
            ek_image_bilinear(c->image, c->src, sx, sy, one);
            for (u32 q = 0; q < 4u; q++) one[q] *= edge;
          }
          for (u32 q = 0; q < 4u; q++) s[q] += one[q];
          cover += 1.0f;
        }
        if (cover == 0.0f) continue;
        f32 share = 1.0f / (f32)(n * n);
        for (u32 q = 0; q < 4u; q++) s[q] *= share;
      }
      for (u32 q = 0; q < 4u; q++) s[q] *= c->tint[q];
      ek_image_blend(p, s, c->how.blend, k);
    }
  }
}

void ek_image_draw_pro(ek_image_t target, ek_image_t image, const ek_image_draw_t *how) {
  if (!ek_image_valid(target) || !ek_image_valid(image)) return;
  ek_image_draw_ctx_t c = { .target = target, .image = image, .how = *how };
  bool all = !how->src.x && !how->src.y && !how->src.width && !how->src.height;
  c.src = all ? ek_image_whole(image) : ek_image_rect_clip(how->src, ek_image_whole(image));
  if (!c.src.width) return;
  if (how->mask.width != target.width || how->mask.height != target.height) c.how.mask = (ek_image_t){0};
  ek_vec2_t scale = { how->scale.x != 0.0f ? how->scale.x : 1.0f, how->scale.y != 0.0f ? how->scale.y : 1.0f };
  f32 turn = how->rotation * (EK_PI / 180.0f), cs = ek_cosf(turn), sn = ek_sinf(turn);
  ek_vec2_t origin = all ? how->origin : (ek_vec2_t){ how->origin.x + (f32)how->src.x, how->origin.y + (f32)how->src.y };
  // The corners, to find the part of the target it covers (and a pixel around: its edges' coverage).
  f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  for (u32 k = 0; k < 4u; k++) {
    f32 x = ((f32)(c.src.x + (k & 1u ? c.src.width : 0)) - origin.x) * scale.x, y = ((f32)(c.src.y + (k & 2u ? c.src.height : 0)) - origin.y) * scale.y;
    f32 px = how->position.x + cs * x - sn * y, py = how->position.y + sn * x + cs * y;
    x0 = EK_MIN(x0, px);
    x1 = EK_MAX(x1, px);
    y0 = EK_MIN(y0, py);
    y1 = EK_MAX(y1, py);
  }
  const f32 pad = 1.0f;
  f32 limit = (f32)(EK_IMAGE_MAX_SIDE * 2u);
  s32 ax = (s32)ek_floorf(EK_CLAMP(x0 - pad, -limit, limit)), ay = (s32)ek_floorf(EK_CLAMP(y0 - pad, -limit, limit));
  c.area = (ek_image_rect_t){ ax, ay, (s32)ek_ceilf(EK_CLAMP(x1 + pad, -limit, limit)) - ax, (s32)ek_ceilf(EK_CLAMP(y1 + pad, -limit, limit)) - ay };
  if (how->clip.width || how->clip.height) c.area = ek_image_rect_clip(c.area, how->clip);
  c.area = ek_image_rect_clip(c.area, ek_image_whole(target));
  f32 dx = how->position.x - origin.x, dy = how->position.y - origin.y;
  c.exact = scale.x == 1.0f && scale.y == 1.0f && how->rotation == 0.0f && dx == ek_floorf(dx) && dy == ek_floorf(dy) && ek_absf(dx) < limit && ek_absf(dy) < limit;
  if (c.exact) {
    c.dx = (s32)dx;
    c.dy = (s32)dy;
    c.area = ek_image_rect_clip(c.area, (ek_image_rect_t){ c.src.x + c.dx, c.src.y + c.dy, c.src.width, c.src.height });
  }
  if (c.area.width <= 0) return;
  c.grow[0] = ek_absf(scale.x);
  c.grow[1] = ek_absf(scale.y);
  c.m[0] = cs / scale.x;
  c.m[1] = sn / scale.x;
  c.m[2] = origin.x - (cs * how->position.x + sn * how->position.y) / scale.x;
  c.m[3] = -sn / scale.y;
  c.m[4] = cs / scale.y;
  c.m[5] = origin.y - (-sn * how->position.x + cs * how->position.y) / scale.y;
  f32 least = EK_MIN(ek_absf(scale.x), ek_absf(scale.y));
  c.samples = how->nearest || least >= 1.0f ? 1u : EK_MIN((u32)ek_ceilf(1.0f / least), 8u);
  ek_color_t tint = ek_color_to_hex(how->tint) ? how->tint : EK_WHITE;
  u8 bytes[4];
  ek_image_put(bytes, tint);
  ek_image_px_load(bytes, c.tint);
  ek_image_rows(ek_image_draw_rows, &c, (u32)c.area.height, (u64)c.area.width * (u32)c.area.height * 2u * c.samples * c.samples);
}

void ek_image_draw(ek_image_t target, ek_image_t image, s32 x, s32 y) {
  ek_image_draw_pro(target, image, &(ek_image_draw_t){ .position = { (f32)x, (f32)y } });
}
