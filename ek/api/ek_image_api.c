// Images and the services they can't include (ek.h): shapes (vector/) and
// text (text/) on images.

static void ek_image_shape_check(const ek_shape_t *shape) {
  if (shape->overflow) EK_LOG(EK_LOG_WARN, "image", "a shape ran out of room for its curves (ek_shape_make's capacity): drawn without them");
}

void ek_image_fill_shape(ek_arena_t *scratch, ek_image_t target, const ek_shape_t *shape, ek_vec2_t position, const ek_image_paint_t *paint) {
  ek_image_shape_check(shape);
  ek_temp_t t = ek_temp_begin(scratch);
  u32 cap = shape->curve_count + ek_shape_contours(shape);
  ek_curve_t *curves = EK_PUSH_ARRAY(scratch, ek_curve_t, EK_MAX(cap, 1u));
  u32 n = ek_shape_fill_curves(shape, curves, cap);
  for (u32 i = 0; i < n; i++) {
    curves[i].p0.x += position.x, curves[i].p0.y += position.y;
    curves[i].p1.x += position.x, curves[i].p1.y += position.y;
    curves[i].p2.x += position.x, curves[i].p2.y += position.y;
  }
  ek_image_fill_curves(scratch, target, curves, n, paint);
  ek_temp_end(t);
}

void ek_image_stroke_shape(ek_arena_t *scratch, ek_image_t target, const ek_shape_t *shape, ek_vec2_t position, f32 width, const ek_image_paint_t *paint) {
  ek_image_shape_check(shape);
  for (u32 c = 0; c < ek_shape_contours(shape); c++) {
    ek_temp_t t = ek_temp_begin(scratch);
    u32 first, count, n = ek_shape_flatten(shape, c, 0.05f, NULL, 0);
    bool closed;
    ek_shape_contour(shape, c, &first, &count, &closed);
    ek_vec2_t *points = EK_PUSH_ARRAY(scratch, ek_vec2_t, EK_MAX(n, 1u));
    n = EK_MIN(ek_shape_flatten(shape, c, 0.05f, points, n), n);
    for (u32 i = 0; i < n; i++) points[i].x += position.x, points[i].y += position.y;
    ek_image_stroke(scratch, target, points, n, width, closed, paint);
    ek_temp_end(t);
  }
}

bool ek_image_draw_text(ek_t *e, ek_arena_t *scratch, ek_image_t target, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style,
                        const ek_image_paint_t *paint) {
  ek_temp_t t = ek_temp_begin(scratch);
  ek_shape_t shape = ek_shape_make(scratch, (u32)EK_MIN(text.len, 100000u) * 256u + 256u);
  bool ok = ek_shape_add_text(e, &shape, text, position, style);
  ek_image_paint_t p = paint ? *paint : (ek_image_paint_t){0};
  if (!ek_color_to_hex(p.color) && style) p.color = style->color;
  ek_image_fill_shape(scratch, target, &shape, (ek_vec2_t){0}, &p);
  ek_temp_end(t);
  return ok;
}

// --- textures ---

bool ek_texture_update_rect(ek_t *e, ek_texture_t texture, ek_image_t image, ek_image_rect_t rect) {
  EK_ASSERT(ek_lane_idx() == 0);
  u32 w = ek_texture_width(e, texture), h = ek_texture_height(e, texture);
  if (!e->render || !w || image.width != w || image.height != h || !image.rgba) return false;
  rect = ek_image_rect_clip(rect, ek_image_whole(image));
  if (!rect.width) return true;
  return ek_render_texture_update_rect(e->render, ek_tex(texture), image.rgba, (u32)rect.x, (u32)rect.y, (u32)rect.width, (u32)rect.height);
}

ek_readback_t ek_texture_read(ek_t *e, ek_texture_t texture) {
  EK_ASSERT(ek_lane_idx() == 0);
  return (ek_readback_t){ e->render ? ek_render_texture_read(e->render, ek_tex(texture)) : 0u };
}

ek_request_status_t ek_readback_status(ek_t *e, ek_readback_t r) {
  u32 w, h;
  if (!e->render || !r.v) return EK_REQUEST_FAILED;
  ek_gpu_read_t state = ek_render_read_poll(e->render, r.v, &w, &h);
  return state == EK_GPU_READ_READY ? EK_REQUEST_DONE : state == EK_GPU_READ_PENDING ? EK_REQUEST_PENDING : EK_REQUEST_FAILED;
}

bool ek_readback_take(ek_t *e, ek_readback_t r, ek_arena_t *arena, ek_image_t *out) {
  u32 w = 0, h = 0;
  *out = (ek_image_t){0};
  if (!e->render || !r.v || ek_render_read_poll(e->render, r.v, &w, &h) != EK_GPU_READ_READY) return false;
  ek_image_t image = ek_image_alloc(arena, w, h, false);
  if (!image.rgba || !ek_render_read_take(e->render, r.v, image.rgba)) return false;
  *out = image;
  return true;
}

bool ek_readback_take_bytes(ek_t *e, ek_readback_t r, ek_arena_t *arena, sp_mem_slice_t *out) {
  u32 w = 0, h = 0;
  *out = (sp_mem_slice_t){0};
  if (!e->render || !r.v || ek_render_read_poll(e->render, r.v, &w, &h) != EK_GPU_READ_READY) return false;
  u64 size = (u64)w * h * 4u; // a buffer's: size / 4 by 1
  u8 *bytes = size ? EK_PUSH_ARRAY_NO_ZERO(arena, u8, size) : NULL; // written in full by the take
  if (!bytes || !ek_render_read_take(e->render, r.v, bytes)) return false;
  *out = (sp_mem_slice_t){ bytes, size };
  return true;
}

void ek_readback_free(ek_t *e, ek_readback_t r) {
  if (e->render && r.v) ek_render_read_free(e->render, r.v);
}

bool ek_offer_file(ek_t *e, const char *name, const void *data, u64 size) {
  EK_ASSERT(ek_lane_idx() == 0);
  return ek_platform_offer_file(e->platform, sp_cstr_as_str(name), (sp_mem_slice_t){ (u8 *)data, size });
}

// --- nine-patches ---

static void ek_nine_part(ek_t *e, ek_texture_t t, ek_rect_t src, ek_rect_t dst, f32 scale, bool tile, ek_color_t tint) {
  if (src.width <= 0.0f || src.height <= 0.0f || dst.width <= 0.0f || dst.height <= 0.0f) return;
  f32 w = src.width * scale, h = src.height * scale;
  // Repeats are cut at the far edges; so many of them that a texel is a hundredth of a pixel just stretch.
  if (!tile || dst.width / w * (dst.height / h) > 4096.0f) {
    ek_draw_texture_rect(e, t, src, dst, tint);
    return;
  }
  for (f32 y = 0; y < dst.height - 0.01f; y += h) {
    f32 ch = EK_MIN(h, dst.height - y);
    for (f32 x = 0; x < dst.width - 0.01f; x += w) {
      f32 cw = EK_MIN(w, dst.width - x);
      ek_draw_texture_rect(e, t, (ek_rect_t){ src.x, src.y, cw / scale, ch / scale }, (ek_rect_t){ dst.x + x, dst.y + y, cw, ch }, tint);
    }
  }
}

void ek_draw_nine_patch_pro(ek_t *e, ek_texture_t texture, const ek_nine_patch_t *p, ek_rect_t dst, ek_color_t tint) {
  f32 tw = (f32)ek_texture_width(e, texture), th = (f32)ek_texture_height(e, texture);
  if (tw <= 0.0f || dst.width <= 0.0f || dst.height <= 0.0f) return;
  ek_rect_t src = p->src.width != 0.0f ? p->src : (ek_rect_t){ 0, 0, tw, th };
  f32 scale = p->scale > 0.0f ? p->scale : 1.0f;
  f32 l = EK_CLAMP(p->left, 0.0f, src.width), r = EK_CLAMP(p->right, 0.0f, src.width - l);
  f32 t = EK_CLAMP(p->top, 0.0f, src.height), b = EK_CLAMP(p->bottom, 0.0f, src.height - t);
  scale = EK_MIN(scale, EK_MIN(l + r > 0.0f ? dst.width / (l + r) : scale, t + b > 0.0f ? dst.height / (t + b) : scale));
  const f32 sx[4] = { src.x, src.x + l, src.x + src.width - r, src.x + src.width }, sy[4] = { src.y, src.y + t, src.y + src.height - b, src.y + src.height };
  const f32 dx[4] = { dst.x, dst.x + l * scale, dst.x + dst.width - r * scale, dst.x + dst.width };
  const f32 dy[4] = { dst.y, dst.y + t * scale, dst.y + dst.height - b * scale, dst.y + dst.height };
  for (u32 j = 0; j < 3u; j++) {
    for (u32 i = 0; i < 3u; i++) {
      if (p->hollow && i == 1u && j == 1u) continue;
      ek_nine_part(e, texture, (ek_rect_t){ sx[i], sy[j], sx[i + 1u] - sx[i], sy[j + 1u] - sy[j] },
                   (ek_rect_t){ dx[i], dy[j], dx[i + 1u] - dx[i], dy[j + 1u] - dy[j] }, scale, p->tile && (i == 1u || j == 1u), tint);
    }
  }
}

void ek_draw_nine_patch(ek_t *e, ek_texture_t texture, f32 margin, ek_rect_t dst, ek_color_t tint) {
  ek_draw_nine_patch_pro(e, texture, &(ek_nine_patch_t){ .left = margin, .top = margin, .right = margin, .bottom = margin }, dst, tint);
}
