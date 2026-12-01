// Images and the services they can't include (ek.h): shapes (vector/) and
// text (text/) on images.

void ek_image_fill_shape(ek_arena_t *scratch, ek_image_t target, const ek_shape_t *shape, ek_vec2_t position, const ek_image_paint_t *paint) {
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
