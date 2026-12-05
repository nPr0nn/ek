// L4 physics debug rendering and engine helpers.
// Unity fragment included by ek_engine.c after ek_shapes_api.c and ek_3d_api.c.

typedef struct {
  ek_t *e;
  ek_phys2d_draw_config_t cfg;
} ek_phys2d_ek_draw_ctx_t;

static ek_phys2d_draw_config_t ek_phys2d_draw_norm_cfg(const ek_phys2d_draw_config_t *cfg) {
  ek_phys2d_draw_config_t out = cfg ? *cfg : (ek_phys2d_draw_config_t){ 0 };
  if (out.scale <= 0.0f) out.scale = 32.0f;
  if (out.force_scale <= 0.0f) out.force_scale = 0.005f;
  if (out.joint_scale <= 0.0f) out.joint_scale = 1.0f;
  if (out.flags == 0u) out.flags = EK_PHYS_DRAW_SHAPES | EK_PHYS_DRAW_JOINTS;
  return out;
}

ek_vec2_t ek_phys2d_world_to_screen(ek_vec2_t world_pt, const ek_phys2d_draw_config_t *cfg) {
  ek_phys2d_draw_config_t c = ek_phys2d_draw_norm_cfg(cfg);
  return (ek_vec2_t){
    c.origin.x + (world_pt.x - c.world_center.x) * c.scale,
    c.origin.y - (world_pt.y - c.world_center.y) * c.scale,
  };
}

ek_vec2_t ek_phys2d_screen_to_world(ek_vec2_t screen_pt, const ek_phys2d_draw_config_t *cfg) {
  ek_phys2d_draw_config_t c = ek_phys2d_draw_norm_cfg(cfg);
  f32 inv = 1.0f / c.scale;
  return (ek_vec2_t){
    c.world_center.x + (screen_pt.x - c.origin.x) * inv,
    c.world_center.y + (c.origin.y - screen_pt.y) * inv,
  };
}

void ek_phys2d_enable_profiling(ek_t *e, ek_phys2d_world_t *w, bool enable) {
  if (!e || !w) return;
  ek_phys2d_world_set_clock(w, (enable && !e->automation.replaying) ? ek_platform_time_ns : NULL);
}

static ek_color_t ek_phys2d_fill_alpha(ek_color_t c, f32 scale) {
  u32 a = (u32)((f32)c.a * scale + 0.5f);
  if (a > 255u) a = 255u;
  return (ek_color_t){ c.r, c.g, c.b, (u8)a };
}

static void ek_phys2d_cb_polygon(const ek_vec2_t *vertices, u32 count, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (count < 2u || color.a == 0u) return;
  ek_vec2_t pts[EK_PHYS2D_MAX_POLY_VERTS + 2u];
  u32 n = count <= EK_PHYS2D_MAX_POLY_VERTS ? count : EK_PHYS2D_MAX_POLY_VERTS;
  for (u32 i = 0u; i < n; i++) pts[i] = ek_phys2d_world_to_screen(vertices[i], &ctx->cfg);
  ek_draw_lines_pro(ctx->e, pts, n, 1.4f, true, &(ek_shape_style_t){ .color = color, .join = EK_JOIN_ROUND });
}

static void ek_phys2d_cb_solid_polygon(ek_phys2d_transform_t xf, const ek_vec2_t *vertices, u32 count, f32 radius, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (count < 3u || color.a == 0u) return;
  u32 n = count <= EK_PHYS2D_MAX_POLY_VERTS ? count : EK_PHYS2D_MAX_POLY_VERTS;
  ek_vec2_t wv[EK_PHYS2D_MAX_POLY_VERTS];
  for (u32 i = 0u; i < n; i++) wv[i] = ek_phys2d_xform_point(xf, vertices[i]);

  ek_color_t fill = ek_phys2d_fill_alpha(color, 0.45f);
  f32 sr = radius * ctx->cfg.scale;

  if (radius <= 0.0f || sr <= 0.25f) {
    ek_vec2_t pts[EK_PHYS2D_MAX_POLY_VERTS];
    for (u32 i = 0u; i < n; i++) pts[i] = ek_phys2d_world_to_screen(wv[i], &ctx->cfg);
    if (fill.a > 0u) ek_draw_polygon(ctx->e, pts, n, fill);
    ek_draw_lines_pro(ctx->e, pts, n, 1.5f, true, &(ek_shape_style_t){ .color = color, .join = EK_JOIN_ROUND });
    return;
  }

  // Inflate convex CCW polygon outward by `radius` with smooth rounded corner arcs (exact collision skin).
  ek_vec2_t edge_n[EK_PHYS2D_MAX_POLY_VERTS];
  for (u32 i = 0u; i < n; i++) {
    ek_vec2_t e = ek_phys2d_normalize(ek_vec2_sub(wv[(i + 1u) % n], wv[i]));
    edge_n[i] = ek_phys2d_right_perp(e);
  }

  enum { ARC_STEPS = 4 };
  ek_vec2_t contour[EK_PHYS2D_MAX_POLY_VERTS * (ARC_STEPS + 1)];
  u32 cn = 0u;
  for (u32 i = 0u; i < n; i++) {
    ek_vec2_t np = edge_n[(i + n - 1u) % n];
    ek_vec2_t nc = edge_n[i];
    f32 dtheta = ek_phys2d_atan2(ek_phys2d_cross(np, nc), ek_vec2_dot(np, nc));
    if (dtheta < 0.0f) dtheta = 0.0f;
    u32 steps = (dtheta * sr > 1.2f) ? ARC_STEPS : 1u;
    for (u32 k = 0u; k <= steps; k++) {
      f32 a = dtheta * ((f32)k / (f32)steps);
      ek_vec2_t dir = ek_phys2d_rot_vec(ek_phys2d_rot_make(a), np);
      ek_vec2_t wp = ek_phys2d_mul_add(wv[i], radius, dir);
      contour[cn++] = ek_phys2d_world_to_screen(wp, &ctx->cfg);
    }
  }

  if (fill.a > 0u) ek_draw_polygon(ctx->e, contour, cn, fill);
  ek_draw_lines_pro(ctx->e, contour, cn, 1.5f, true, &(ek_shape_style_t){ .color = color, .join = EK_JOIN_ROUND });
}

static void ek_phys2d_cb_circle(ek_vec2_t center, f32 radius, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (color.a == 0u) return;
  ek_vec2_t sc = ek_phys2d_world_to_screen(center, &ctx->cfg);
  f32 sr = ek_phys_maxf(radius * ctx->cfg.scale, 1.0f);
  ek_draw_circle_pro(ctx->e, sc, sr, &(ek_shape_style_t){ .color = color, .outline = 1.5f });
}

static void ek_phys2d_cb_solid_circle(ek_phys2d_transform_t xf, f32 radius, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (color.a == 0u) return;
  ek_vec2_t sc = ek_phys2d_world_to_screen(xf.p, &ctx->cfg);
  f32 sr = ek_phys_maxf(radius * ctx->cfg.scale, 1.5f);
  ek_color_t fill = ek_phys2d_fill_alpha(color, 0.45f);
  if (fill.a > 0u) ek_draw_circle(ctx->e, sc, sr, fill);
  ek_draw_circle_pro(ctx->e, sc, sr, &(ek_shape_style_t){ .color = color, .outline = 1.5f });
  // Orientation spoke along local +X so rotation is visible
  ek_vec2_t tip = ek_phys2d_world_to_screen(ek_phys2d_xform_point(xf, (ek_vec2_t){ radius, 0.0f }), &ctx->cfg);
  ek_draw_line(ctx->e, sc, tip, 1.4f, color);
}

static void ek_phys2d_cb_solid_capsule(ek_vec2_t p1, ek_vec2_t p2, f32 radius, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (color.a == 0u) return;
  ek_vec2_t s1 = ek_phys2d_world_to_screen(p1, &ctx->cfg);
  ek_vec2_t s2 = ek_phys2d_world_to_screen(p2, &ctx->cfg);
  f32 sr = ek_phys_maxf(radius * ctx->cfg.scale, 1.5f);
  ek_color_t fill = ek_phys2d_fill_alpha(color, 0.45f);
  if (fill.a > 0u) {
    ek_draw_line_pro(ctx->e, s1, s2, 2.0f * sr, &(ek_shape_style_t){ .color = fill, .cap = EK_CAP_ROUND });
  }
  ek_vec2_t d = { s2.x - s1.x, s2.y - s1.y };
  f32 len = ek_vec2_length(d);
  if (len <= 1e-4f) {
    ek_draw_circle_pro(ctx->e, s1, sr, &(ek_shape_style_t){ .color = color, .outline = 1.5f });
    return;
  }
  // Smooth closed outer stadium contour
  ek_vec2_t ax = { d.x / len, d.y / len };
  ek_vec2_t perp = { -ax.y, ax.x };
  enum { ARC_SEGS = 10 };
  ek_vec2_t pts[(ARC_SEGS + 1) * 2];
  u32 n = 0u;
  for (u32 i = 0u; i <= ARC_SEGS; i++) {
    f32 a = (f32)i * (EK_PI / (f32)ARC_SEGS);
    f32 c = ek_cosf(a), sn = ek_sinf(a);
    pts[n++] = (ek_vec2_t){ s2.x + sr * (c * perp.x + sn * ax.x), s2.y + sr * (c * perp.y + sn * ax.y) };
  }
  for (u32 i = 0u; i <= ARC_SEGS; i++) {
    f32 a = (f32)i * (EK_PI / (f32)ARC_SEGS);
    f32 c = ek_cosf(a), sn = ek_sinf(a);
    pts[n++] = (ek_vec2_t){ s1.x + sr * (-c * perp.x - sn * ax.x), s1.y + sr * (-c * perp.y - sn * ax.y) };
  }
  ek_draw_lines_pro(ctx->e, pts, n, 1.5f, true, &(ek_shape_style_t){ .color = color, .join = EK_JOIN_ROUND });
  ek_draw_line(ctx->e, s1, s2, 1.1f, ek_phys2d_fill_alpha(color, 0.55f));
}

static void ek_phys2d_cb_line(ek_vec2_t p1, ek_vec2_t p2, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (color.a == 0u) return;
  ek_draw_line(ctx->e, ek_phys2d_world_to_screen(p1, &ctx->cfg), ek_phys2d_world_to_screen(p2, &ctx->cfg), 1.8f, color);
}

static void ek_phys2d_cb_transform(ek_phys2d_transform_t xf, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  f32 axis = 0.25f * ctx->cfg.joint_scale;
  ek_vec2_t o  = ek_phys2d_world_to_screen(xf.p, &ctx->cfg);
  ek_vec2_t px = ek_phys2d_world_to_screen(ek_phys2d_xform_point(xf, (ek_vec2_t){ axis, 0.0f }), &ctx->cfg);
  ek_vec2_t py = ek_phys2d_world_to_screen(ek_phys2d_xform_point(xf, (ek_vec2_t){ 0.0f, axis }), &ctx->cfg);
  ek_draw_line(ctx->e, o, px, 1.8f, EK_COLOR(242, 76, 76, 235));
  ek_draw_line(ctx->e, o, py, 1.8f, EK_COLOR(76, 230, 102, 235));
}

static void ek_phys2d_cb_point(ek_vec2_t p, f32 size, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (color.a == 0u) return;
  ek_vec2_t sp = ek_phys2d_world_to_screen(p, &ctx->cfg);
  f32 r = ek_phys_maxf(size * 0.5f, 2.2f);
  ek_draw_circle(ctx->e, sp, r + 0.8f, EK_COLOR(12, 14, 20, (u8)((u32)color.a * 180u / 255u)));
  ek_draw_circle(ctx->e, sp, r, color);
}

static void ek_phys2d_cb_string(ek_vec2_t p, const char *text, ek_color_t color, void *vctx) {
  ek_phys2d_ek_draw_ctx_t *ctx = (ek_phys2d_ek_draw_ctx_t *)vctx;
  if (!text || !text[0] || color.a == 0u) return;
  ek_draw_text_pro(ctx->e, sp_cstr_as_str(text), ek_phys2d_world_to_screen(p, &ctx->cfg),
                   &(ek_text_style_t){ .size = 12.0f, .color = color });
}

void ek_phys2d_debug_draw_ek(ek_t *e, ek_phys2d_world_t *w, const ek_phys2d_draw_config_t *cfg) {
  if (!e || !w) return;
  ek_phys2d_ek_draw_ctx_t ctx = { .e = e, .cfg = ek_phys2d_draw_norm_cfg(cfg) };
  f32 cw = (f32)ek_canvas_width(e);
  f32 ch = (f32)ek_canvas_height(e);
  ek_vec2_t wmin = ek_phys2d_screen_to_world((ek_vec2_t){ 0.0f, ch }, &ctx.cfg);
  ek_vec2_t wmax = ek_phys2d_screen_to_world((ek_vec2_t){ cw, 0.0f }, &ctx.cfg);
  f32 pad = 2.0f + 64.0f / ctx.cfg.scale;

  ek_phys2d_debug_draw_t dd = {
    .draw_polygon       = ek_phys2d_cb_polygon,
    .draw_solid_polygon = ek_phys2d_cb_solid_polygon,
    .draw_circle        = ek_phys2d_cb_circle,
    .draw_solid_circle  = ek_phys2d_cb_solid_circle,
    .draw_solid_capsule = ek_phys2d_cb_solid_capsule,
    .draw_line          = ek_phys2d_cb_line,
    .draw_transform     = ek_phys2d_cb_transform,
    .draw_point         = ek_phys2d_cb_point,
    .draw_string        = ek_phys2d_cb_string,
    .bounds             = { { wmin.x - pad, wmin.y - pad }, { wmax.x + pad, wmax.y + pad } },
    .use_bounds         = (cw > 0.0f && ch > 0.0f),
    .flags              = ctx.cfg.flags,
    .force_scale        = ctx.cfg.force_scale,
    .joint_scale        = ctx.cfg.joint_scale,
    .ctx                = &ctx,
  };
  ek_phys2d_world_draw(w, &dd);
}
