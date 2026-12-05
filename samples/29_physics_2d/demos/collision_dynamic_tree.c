// Collision / Dynamic Tree: the bounding volume hierarchy on its own, as a spatial structure. A grid of boxes (some
// moving each step) in a tree; the mouse casts a ray through it, with shift it queries a box. Boxes the ray or the
// query reached turn green. Box2D's debug build has 100 rows and columns (1000 in release); so does this one.

typedef struct {
  ek_phys2d_aabb_t box, fat_box;
  ek_vec2_t position, width;
  s32 proxy_id;
  s32 ray_stamp, query_stamp;
  bool moved;
} dynamic_tree_proxy_t;

typedef struct {
  ek_arena_t *arena; // the tree and its proxies, made again when the grid changes
  ek_phys2d_tree_t *tree;
  s32 row_count, column_count;
  dynamic_tree_proxy_t *proxies;
  s32 proxy_capacity, proxy_count;
  s32 time_stamp;
  f32 fill, move_fraction, move_delta, ratio, grid;
  ek_vec2_t start_point, end_point;
  bool ray_drag, query_drag;
} dynamic_tree_t;

static void dynamic_tree_build(demo_ctx_t *c, dynamic_tree_t *s) {
  if (!s->arena) s->arena = ek_arena_create(EK_GB(1));
  if (!s->arena) return;
  ek_arena_clear(s->arena);
  s->proxy_capacity = s->row_count * s->column_count;
  s->proxies = EK_PUSH_ARRAY(s->arena, dynamic_tree_proxy_t, (u32)s->proxy_capacity);
  s->proxy_count = 0;
  s->tree = ek_phys2d_tree_create(s->arena, (u32)s->proxy_capacity);

  const ek_vec2_t margin = { 0.1f, 0.1f };
  f32 y = -4.0f;
  for (s32 i = 0; i < s->row_count; ++i) {
    f32 x = -40.0f;
    for (s32 j = 0; j < s->column_count; ++j) {
      f32 fill_test = demo_random_float_range(c, 0.0f, 1.0f);
      if (fill_test <= s->fill) {
        dynamic_tree_proxy_t *p = &s->proxies[s->proxy_count];
        p->position = (ek_vec2_t){ x, y };
        f32 ratio = demo_random_float_range(c, 1.0f, s->ratio);
        f32 width = demo_random_float_range(c, 0.1f, 0.5f);
        if (demo_random_float(c) > 0.0f) p->width = (ek_vec2_t){ ratio * width, width };
        else p->width = (ek_vec2_t){ width, ratio * width };
        p->box = (ek_phys2d_aabb_t){ { x, y }, { x + p->width.x, y + p->width.y } };
        p->fat_box = (ek_phys2d_aabb_t){ ek_vec2_sub(p->box.lower, margin), ek_vec2_add(p->box.upper, margin) };
        p->proxy_id = ek_phys2d_tree_create_proxy(s->tree, p->fat_box, ek_phys_filter_default().category_bits, (u64)s->proxy_count);
        p->ray_stamp = -1;
        p->query_stamp = -1;
        p->moved = false;
        ++s->proxy_count;
      }
      x += s->grid;
    }
    y += s->grid;
  }
}

static void dynamic_tree_create(demo_ctx_t *c) {
  dynamic_tree_t *s = DEMO_STATE(dynamic_tree_t, c);
  c->camera_center = (ek_vec2_t){ 500.0f, 500.0f };
  c->camera_zoom = 25.0f * 21.0f;
  s->arena = NULL;
  s->fill = 0.25f;
  s->move_fraction = 0.05f;
  s->move_delta = 0.1f;
  s->ratio = 5.0f;
  s->grid = 1.0f;
  s->row_count = 100;
  s->column_count = 100;
  dynamic_tree_build(c, s);
  s->time_stamp = 0;
  s->start_point = s->end_point = (ek_vec2_t){ 0.0f, 0.0f };
  s->query_drag = s->ray_drag = false;
}

static void dynamic_tree_destroy(demo_ctx_t *c) {
  dynamic_tree_t *s = DEMO_STATE(dynamic_tree_t, c);
  if (s->arena) ek_arena_destroy(s->arena);
  s->arena = NULL;
  s->tree = NULL;
}

static void dynamic_tree_changed(demo_ctx_t *c, u32 param) {
  if (param <= 4u) dynamic_tree_build(c, DEMO_STATE(dynamic_tree_t, c)); // rows, columns, fill, grid, ratio
}

static bool dynamic_tree_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  dynamic_tree_t *s = DEMO_STATE(dynamic_tree_t, c);
  if (button != DEMO_MOUSE_LEFT) return true;
  if (mods == 0 && !s->query_drag) {
    s->ray_drag = true;
    s->start_point = s->end_point = p;
  } else if (mods == DEMO_MOD_SHIFT && !s->ray_drag) {
    s->query_drag = true;
    s->start_point = s->end_point = p;
  }
  return true;
}

static bool dynamic_tree_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  dynamic_tree_t *s = DEMO_STATE(dynamic_tree_t, c);
  if (button == DEMO_MOUSE_LEFT) s->query_drag = s->ray_drag = false;
  return true;
}

static void dynamic_tree_mouse_move(demo_ctx_t *c, ek_vec2_t p) { DEMO_STATE(dynamic_tree_t, c)->end_point = p; }

static bool dynamic_tree_query_cb(s32 proxy_id, u64 user_data, void *ctx) {
  dynamic_tree_t *s = (dynamic_tree_t *)ctx;
  dynamic_tree_proxy_t *proxy = &s->proxies[user_data];
  EK_ASSERT(proxy->proxy_id == proxy_id);
  (void)proxy_id;
  proxy->query_stamp = s->time_stamp;
  return true;
}

static f32 dynamic_tree_ray_cb(const ek_phys2d_ray_input_t *input, s32 proxy_id, u64 user_data, void *ctx) {
  dynamic_tree_t *s = (dynamic_tree_t *)ctx;
  dynamic_tree_proxy_t *proxy = &s->proxies[user_data];
  EK_ASSERT(proxy->proxy_id == proxy_id);
  (void)proxy_id;
  proxy->ray_stamp = s->time_stamp;
  return input->max_fraction;
}

static void dynamic_tree_step(demo_ctx_t *c) {
  dynamic_tree_t *s = DEMO_STATE(dynamic_tree_t, c);
  if (!s->tree) return;
  if (s->query_drag) {
    ek_vec2_t p1 = s->start_point, p2 = s->end_point;
    ek_phys2d_aabb_t box = { { p1.x < p2.x ? p1.x : p2.x, p1.y < p2.y ? p1.y : p2.y }, { p1.x > p2.x ? p1.x : p2.x, p1.y > p2.y ? p1.y : p2.y } };
    ek_phys2d_tree_query(s->tree, box, ek_phys_filter_default().mask_bits, dynamic_tree_query_cb, s);
    demo_draw_bounds(c, box, DEMO_COLOR_WHITE);
  }
  if (s->ray_drag) {
    ek_phys2d_ray_input_t input = { s->start_point, ek_vec2_sub(s->end_point, s->start_point), 1.0f };
    ek_phys2d_tree_stats_t result = ek_phys2d_tree_ray_cast(s->tree, &input, ek_phys_filter_default().mask_bits, dynamic_tree_ray_cb, s);
    demo_draw_segment(c, s->start_point, s->end_point, DEMO_COLOR_WHITE);
    demo_draw_point(c, s->start_point, 5.0f, DEMO_COLOR_GREEN);
    demo_draw_point(c, s->end_point, 5.0f, DEMO_COLOR_RED);
    demo_text(c, "node visits = {}, leaf visits = {}", sp_fmt_uint(result.node_visits), sp_fmt_uint(result.leaf_visits));
  }

  const ek_vec2_t margin = { 0.1f, 0.1f };
  for (s32 i = 0; i < s->proxy_count; ++i) {
    dynamic_tree_proxy_t *p = &s->proxies[i];
    bool hit = p->query_stamp == s->time_stamp || p->ray_stamp == s->time_stamp;
    demo_draw_bounds(c, p->box, hit ? DEMO_COLOR_GREEN : DEMO_COLOR_BLUE);

    f32 move_test = demo_random_float_range(c, 0.0f, 1.0f);
    p->moved = false;
    if (s->move_fraction > move_test) {
      f32 dx = s->move_delta * demo_random_float(c);
      f32 dy = s->move_delta * demo_random_float(c);
      p->position.x += dx;
      p->position.y += dy;
      p->box.lower = (ek_vec2_t){ p->position.x + dx, p->position.y + dy };
      p->box.upper = (ek_vec2_t){ p->position.x + dx + p->width.x, p->position.y + dy + p->width.y };
      if (!ek_phys2d_aabb_contains(p->fat_box, p->box)) {
        p->fat_box = (ek_phys2d_aabb_t){ ek_vec2_sub(p->box.lower, margin), ek_vec2_add(p->box.upper, margin) };
        p->moved = true;
      }
    }
  }

  u64 start = ek_phys2d_world_clock_ns(c->world);
  for (s32 i = 0; i < s->proxy_count; ++i) {
    if (s->proxies[i].moved) ek_phys2d_tree_move_proxy(s->tree, s->proxies[i].proxy_id, s->proxies[i].fat_box);
  }
  f32 ms = (f32)((f64)(ek_phys2d_world_clock_ns(c->world) - start) * 1e-6);
  demo_text(c, "incremental : {} ms", sp_fmt_str(demo_f(c, ms, 3)));

  u32 height = ek_phys2d_tree_get_height(s->tree);
  f32 area_ratio = ek_phys2d_tree_get_area_ratio(s->tree);
  s32 hmin = (s32)ek_ceilf(ek_log2f((f32)s->proxy_count) - 1.0f);
  demo_text(c, "proxies = {}, height = {}, hmin = {}, area ratio = {}", sp_fmt_int(s->proxy_count), sp_fmt_uint(height), sp_fmt_int(hmin),
            sp_fmt_str(demo_f(c, area_ratio, 1)));
  ek_phys2d_tree_validate(s->tree);
  s->time_stamp += 1;
}

static const demo_param_t DYNAMIC_TREE_PARAMS[] = {
  DEMO_PARAM_S32(dynamic_tree_t, row_count, "rows", 0, 1000),
  DEMO_PARAM_S32(dynamic_tree_t, column_count, "columns", 0, 1000),
  DEMO_PARAM_F32(dynamic_tree_t, fill, "fill", 0.0f, 1.0f),
  DEMO_PARAM_F32(dynamic_tree_t, grid, "grid", 0.5f, 2.0f),
  DEMO_PARAM_F32(dynamic_tree_t, ratio, "ratio", 1.0f, 10.0f),
  DEMO_PARAM_F32(dynamic_tree_t, move_fraction, "move", 0.0f, 1.0f),
  DEMO_PARAM_F32(dynamic_tree_t, move_delta, "delta", 0.0f, 1.0f),
};

static const demo_def_t DEMO_DYNAMIC_TREE = {
  .category = "Collision",
  .name = "Dynamic Tree",
  .help = "The tree on its own. Drag to cast a ray; shift + drag queries a box.",
  .state_size = sizeof(dynamic_tree_t),
  .params = DEMO_PARAMS(DYNAMIC_TREE_PARAMS),
  .create = dynamic_tree_create,
  .destroy = dynamic_tree_destroy,
  .step = dynamic_tree_step,
  .mouse_down = dynamic_tree_mouse_down,
  .mouse_up = dynamic_tree_mouse_up,
  .mouse_move = dynamic_tree_mouse_move,
  .changed = dynamic_tree_changed,
};
