// ek.h's SVG images: documents parsed by vector/ek_svg.c into their own
// arena, each fill built into a Slug record in the global buffer once (the
// text module's store, which mirrors to the GPU), then drawn as one quad per
// fill and polylines per stroke. Unity fragment after ek_shapes_api.c.
//
// Records stay in the store after an unload (it only grows): SVGs are assets
// loaded once, not per frame. A fill the store has no room for is built into
// frame memory at each draw instead.

#define EK_SVG_SLOTS 256u
#define EK_SVG_ARENA EK_MB(256) // address space a document may use

typedef struct {
  ek_arena_t *arena; // NULL: free
  ek_svg_doc_t doc;
  u32 *fills;        // per item: its fill's record offset in the global buffer; UINT32_MAX: none there
} ek_svg_asset_t;

struct ek_svg_api {
  ek_pool_t pool;
  ek_svg_asset_t svgs[EK_SVG_SLOTS];
};

static ek_svg_asset_t *ek_svg_asset(ek_t *e, ek_svg_t svg) {
  if (!e->svg || !ek_pool_alive(&e->svg->pool, svg.v)) return NULL;
  return &e->svg->svgs[ek_handle_index(svg.v)];
}

static void ek_svg_api_shutdown(ek_t *e) {
  if (!e->svg) return;
  for (u32 i = 0; i < EK_SVG_SLOTS; i++) {
    if (e->svg->svgs[i].arena) ek_arena_destroy(e->svg->svgs[i].arena);
  }
  e->svg = NULL;
}

ek_svg_t ek_svg_load_memory(ek_t *e, sp_str_t text) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  if (!e->svg) {
    e->svg = EK_PUSH(e->arena, ek_svg_api_t);
    ek_pool_init(&e->svg->pool, e->arena, EK_SVG_SLOTS);
  }
  u32 handle = ek_pool_alloc(&e->svg->pool);
  if (!handle) {
    EK_LOG(EK_LOG_ERROR, "svg", "too many SVG images ({} at once)", sp_fmt_uint(EK_SVG_SLOTS));
    return (ek_svg_t){0};
  }
  ek_svg_asset_t *a = &e->svg->svgs[ek_handle_index(handle)];
  *a = (ek_svg_asset_t){ .arena = ek_arena_create(EK_SVG_ARENA) };
  sp_str_t error = sp_str_lit("out of memory");
  if (!a->arena || !ek_svg_parse(text, a->arena, &a->doc, &error)) {
    EK_LOG(EK_LOG_ERROR, "svg", "not an SVG image: {}", sp_fmt_str(error));
    if (a->arena) ek_arena_destroy(a->arena);
    *a = (ek_svg_asset_t){0};
    ek_pool_free(&e->svg->pool, handle);
    return (ek_svg_t){0};
  }
  if (a->doc.skipped) {
    EK_LOG(EK_LOG_INFO, "svg", "{} unsupported elements or features left out (text, filters, CSS, masks...)",
           sp_fmt_uint(a->doc.skipped));
  }
  // Fills into the global buffer, for good.
  a->fills = EK_PUSH_ARRAY(a->arena, u32, EK_MAX(a->doc.item_count, 1u));
  for (u32 i = 0; i < a->doc.item_count; i++) {
    const ek_svg_item_t *it = &a->doc.items[i];
    a->fills[i] = UINT32_MAX;
    if (it->fill.kind == EK_SVG_PAINT_NONE || !e->slug) continue;
    ek_temp_t scratch = ek_scratch_begin(NULL);
    u32 cap = it->shape.curve_count + ek_shape_contours(&it->shape);
    ek_curve_t *curves = EK_PUSH_ARRAY(scratch.arena, ek_curve_t, cap);
    u32 n = ek_shape_fill_curves(&it->shape, curves, cap);
    u32 *words;
    u32 len = n ? ek_fill_build(scratch.arena, curves, n, it->shape.bounds, &words) : 0;
    u32 offset;
    if (len && ek_slug_store_add(e->slug, words, len, &offset) == EK_SLUG_OK) a->fills[i] = offset;
    ek_temp_end(scratch);
  }
  return (ek_svg_t){ handle };
}

static ek_svg_t ek_svg_load_raw(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t file = {0};
  ek_svg_t svg = {0};
  if (ek_platform_read_data(e->platform, scratch.arena, sp_cstr_as_str(path ? path : ""), &file)) {
    EK_LOG(EK_LOG_ERROR, "svg", "{}: can't read it (packaged data, next to the executable)", sp_fmt_cstr(path ? path : ""));
  } else {
    svg = ek_svg_load_memory(e, (sp_str_t){ (const c8 *)file.data, (u32)file.len });
  }
  ek_temp_end(scratch);
  return svg;
}

ek_svg_t ek_svg_load(ek_t *e, const char *path) {
  ek_svg_t svg = ek_svg_load_raw(e, path);
  if (svg.v && path) ek_reload_watch_svg(e, svg.v, sp_cstr_as_str(path));
  return svg;
}

void ek_svg_unload(ek_t *e, ek_svg_t svg) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing);
  ek_reload_unwatch_svg(e, svg.v);
  ek_svg_asset_t *a = ek_svg_asset(e, svg);
  if (!a) return;
  ek_arena_destroy(a->arena);
  *a = (ek_svg_asset_t){0};
  ek_pool_free(&e->svg->pool, svg.v);
}

ek_vec2_t ek_svg_size(ek_t *e, ek_svg_t svg) {
  ek_svg_asset_t *a = ek_svg_asset(e, svg);
  return a ? (ek_vec2_t){ a->doc.width, a->doc.height } : (ek_vec2_t){0};
}

const ek_svg_doc_t *ek_svg_doc(ek_t *e, ek_svg_t svg) {
  ek_svg_asset_t *a = ek_svg_asset(e, svg);
  return a ? &a->doc : NULL;
}

static ek_join_t ek_svg_join_of(ek_svg_join_t j) {
  return j == EK_SVG_JOIN_ROUND ? EK_JOIN_ROUND : j == EK_SVG_JOIN_BEVEL ? EK_JOIN_BEVEL : EK_JOIN_MITER;
}

// A gradient paint as the renderer's (colours times tint).
static void ek_svg_render_paint(const ek_svg_paint_t *p, ek_color_t tint, ek_render_paint_t *out) {
  *out = (ek_render_paint_t){0};
  u32 kind = p->kind == EK_SVG_PAINT_RADIAL ? EK_RENDER_PAINT_RADIAL : EK_RENDER_PAINT_LINEAR;
  out->flags = kind | p->stop_count << EK_RENDER_PAINT_STOPS_SHIFT | (u32)p->spread << EK_RENDER_PAINT_SPREAD_SHIFT;
  EK_MEM_COPY(out->m, p->m.m, sizeof(out->m));
  for (u32 k = 0; k < p->stop_count && k < 4u; k++) {
    out->colors[k] = ek_color_bits(ek_color_mul(p->colors[k], tint));
    out->stops |= (u32)EK_CLAMP(p->stops[k] * 255.0f + 0.5f, 0.0f, 255.0f) << (8u * k);
  }
}

void ek_draw_svg_pro(ek_t *e, ek_svg_t svg, ek_rect_t dst, ek_vec2_t origin, f32 rotation, ek_color_t tint) {
  EK_ASSERT(e->drawing);
  ek_svg_asset_t *a = ek_svg_asset(e, svg);
  if (!e->render || !a || !tint.a) return;
  const ek_svg_doc_t *doc = &a->doc;
  ek_rect_t view = doc->view;
  if (view.width <= 0.0f || view.height <= 0.0f) return;
  // The view into dst (meet, centred), then turned about origin and placed like a texture.
  f32 k = EK_MIN(ek_absf(dst.width) / view.width, ek_absf(dst.height) / view.height);
  f32 ox = 0.5f * (ek_absf(dst.width) - view.width * k), oy = 0.5f * (ek_absf(dst.height) - view.height * k);
  ek_affine_t fit = { { k, 0.0f, ox - view.x * k - origin.x, 0.0f, k, oy - view.y * k - origin.y } };
  ek_affine_t place = ek_affine_make(dst.x, dst.y, rotation, 1.0f, 1.0f);
  ek_affine_t xf = ek_affine_then(&fit, &place);
  ek_affine_t inv = ek_affine_invert(&xf);
  f32 margin = 1.5f / ek_style_zoom(e);
  for (u32 i = 0; i < doc->item_count; i++) {
    const ek_svg_item_t *it = &doc->items[i];
    if (it->fill.kind != EK_SVG_PAINT_NONE) {
      ek_render_fill_part_t part = {0};
      ek_fill_quad(&xf, it->shape.bounds, margin, part.corners, part.uv);
      ek_render_fill_t fill = { .offset = a->fills[i], .even_odd = it->even_odd };
      ek_render_paint_t paint;
      ek_color_t color = tint;
      if (it->fill.kind == EK_SVG_PAINT_COLOR) {
        color = ek_color_mul(it->fill.color, tint);
      } else {
        ek_svg_render_paint(&it->fill, tint, &paint);
        fill.paint = &paint;
        color = EK_WHITE;
      }
      if (a->fills[i] != UINT32_MAX) {
        ek_render_fill(e->render, &part, 1, color, &fill);
      } else { // no room in the store: this frame's memory
        ek_temp_t scratch = ek_scratch_begin(NULL);
        u32 cap = it->shape.curve_count + ek_shape_contours(&it->shape);
        ek_curve_t *curves = EK_PUSH_ARRAY(scratch.arena, ek_curve_t, cap);
        u32 n = ek_shape_fill_curves(&it->shape, curves, cap);
        fill.count = n ? ek_fill_build(scratch.arena, curves, n, it->shape.bounds, (u32 **)&fill.words) : 0;
        if (fill.count) ek_render_fill(e->render, &part, 1, color, &fill);
        ek_temp_end(scratch);
      }
    }
    if (it->stroke.kind != EK_SVG_PAINT_NONE && it->stroke_width > 0.0f) {
      ek_render_stroke_t st = {
        .width = it->stroke_width * k,
        .flags = it->cap == EK_SVG_CAP_ROUND ? EK_RENDER_CAP_ROUND
                 : it->cap == EK_SVG_CAP_SQUARE ? EK_RENDER_CAP_SQUARE : EK_RENDER_CAP_BUTT,
        .dash = it->dash * k,
        .gap = it->gap * k,
        .phase = it->dash_offset * k,
        .miter_limit = it->miter_limit,
      };
      ek_color_t color;
      const ek_svg_paint_t *p = &it->stroke;
      if (p->kind == EK_SVG_PAINT_COLOR) {
        color = ek_color_mul(p->color, tint);
      } else {
        // Strokes take two-colour gradients: the first and last stops.
        color = ek_color_mul(p->colors[0], tint);
        st.color2 = ek_color_bits(ek_color_mul(p->colors[p->stop_count - 1u], tint));
        const f32 *m = p->m.m, *q = inv.m;
        if (p->kind == EK_SVG_PAINT_LINEAR) {
          st.flags |= EK_RENDER_GRADIENT_LINEAR;
          st.g[0] = m[0] * q[0] + m[1] * q[3];
          st.g[1] = m[0] * q[1] + m[1] * q[4];
          st.g[2] = m[0] * q[2] + m[1] * q[5] + m[2];
        } else { // circular about where t is 0, its radius from the map's scale
          ek_affine_t pm = p->m;
          ek_affine_t pinv = ek_affine_invert(&pm);
          ek_vec2_t c = ek_affine_apply(&xf, (ek_vec2_t){ pinv.m[2], pinv.m[5] });
          f32 r = ek_affine_scale(&pinv) * ek_affine_scale(&xf);
          st.flags |= EK_RENDER_GRADIENT_RADIAL;
          st.g[0] = c.x;
          st.g[1] = c.y;
          st.g[2] = 1.0f / EK_MAX(r, 1e-6f);
        }
      }
      ek_stroke_shape(e, &it->shape, &xf, color, &st, ek_svg_join_of(it->join));
    }
  }
}

void ek_draw_svg(ek_t *e, ek_svg_t svg, ek_rect_t dst, ek_color_t tint) {
  ek_draw_svg_pro(e, svg, dst, (ek_vec2_t){0}, 0.0f, tint);
}
