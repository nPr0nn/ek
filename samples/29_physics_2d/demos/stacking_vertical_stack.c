// Stacking / Vertical Stack: continuous collision. Bullets (dynamic bodies that collide continuously with other
// dynamic bodies) are fired into stacks; turn continuous off and a bullet can push a box through the wall.
enum { VSTACK_MAX_COLUMNS = 10, VSTACK_MAX_ROWS = 160, VSTACK_MAX_BULLETS = 8 };
enum { VSTACK_CIRCLE = 0, VSTACK_BOX };

typedef struct {
  ek_phys2d_body_h bullets[VSTACK_MAX_BULLETS];
  ek_phys2d_body_h bodies[VSTACK_MAX_ROWS * VSTACK_MAX_COLUMNS];
  s32 column_count;
  s32 row_count;
  s32 bullet_count;
  s32 shape_type;
  s32 bullet_type;
} vertical_stack_t;

static void vertical_stack_create_stacks(demo_ctx_t *c) {
  vertical_stack_t *s = DEMO_STATE(vertical_stack_t, c);
  for (s32 i = 0; i < VSTACK_MAX_ROWS * VSTACK_MAX_COLUMNS; ++i) {
    if (s->bodies[i].v != 0u) {
      ek_phys2d_body_destroy(c->world, s->bodies[i]);
      s->bodies[i] = (ek_phys2d_body_h){ 0 };
    }
  }
  ek_phys2d_circle_t circle = { .radius = 0.5f };
  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(0.45f, 0.45f, 0.05f);
  ek_phys2d_shape_desc_t sd = { .density = 1.0f, .material.friction = 0.3f };
  f32 offset = s->shape_type == VSTACK_CIRCLE ? 0.0f : 0.01f;
  f32 dx = -3.0f;
  f32 xroot = 8.0f;
  for (s32 j = 0; j < s->column_count; ++j) {
    f32 x = xroot + (f32)j * dx;
    for (s32 i = 0; i < s->row_count; ++i) {
      s32 n = j * s->row_count + i;
      f32 shift = (i % 2 == 0 ? -offset : offset);
      ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { x + shift, 0.5f + 1.0f * (f32)i } };
      ek_phys2d_body_h body = ek_phys2d_body_create(c->world, &bd);
      s->bodies[n] = body;
      if (s->shape_type == VSTACK_CIRCLE) ek_phys2d_shape_create_circle(c->world, body, &sd, &circle);
      else ek_phys2d_shape_create_polygon(c->world, body, &sd, &box);
    }
  }
}

static void vertical_stack_destroy_body(demo_ctx_t *c) {
  vertical_stack_t *s = DEMO_STATE(vertical_stack_t, c);
  for (s32 j = 0; j < s->column_count; ++j) {
    for (s32 i = 0; i < s->row_count; ++i) {
      s32 n = j * s->row_count + i;
      if (s->bodies[n].v != 0u) {
        ek_phys2d_body_destroy(c->world, s->bodies[n]);
        s->bodies[n] = (ek_phys2d_body_h){ 0 };
        break;
      }
    }
  }
}

static void vertical_stack_destroy_bullets(demo_ctx_t *c) {
  vertical_stack_t *s = DEMO_STATE(vertical_stack_t, c);
  for (s32 i = 0; i < VSTACK_MAX_BULLETS; ++i) {
    if (s->bullets[i].v != 0u) {
      ek_phys2d_body_destroy(c->world, s->bullets[i]);
      s->bullets[i] = (ek_phys2d_body_h){ 0 };
    }
  }
}

static void vertical_stack_fire_bullets(demo_ctx_t *c) {
  vertical_stack_t *s = DEMO_STATE(vertical_stack_t, c);
  ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.25f };
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.25f, 0.25f);
  ek_phys2d_shape_desc_t sd = { .density = 4.0f };
  for (s32 i = 0; i < s->bullet_count; ++i) {
    f32 speed = demo_random_float_range(c, 200.0f, 300.0f);
    ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .position = { -26.7f - (f32)i, 6.0f }, .linear_velocity = { speed, 0.0f },
                             .is_bullet = true };
    ek_phys2d_body_h bullet = ek_phys2d_body_create(c->world, &bd);
    if (s->bullet_type == VSTACK_BOX) ek_phys2d_shape_create_polygon(c->world, bullet, &sd, &box);
    else ek_phys2d_shape_create_circle(c->world, bullet, &sd, &circle);
    s->bullets[i] = bullet; // as in Box2D, a second volley without "Fire Bullets" leaves the first in the world
  }
}

static void vertical_stack_create(demo_ctx_t *c) {
  vertical_stack_t *s = DEMO_STATE(vertical_stack_t, c);
  c->camera_center = (ek_vec2_t){ -7.0f, 9.0f };
  c->camera_zoom = 14.0f;
  {
    ek_phys2d_body_h ground = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){ 0 });
    ek_phys2d_segment_t segment = { { 10.0f, 0.0f }, { 10.0f, 80.0f } };
    ek_phys2d_shape_create_segment(c->world, ground, NULL, &segment);
    segment = (ek_phys2d_segment_t){ { -100.0f, 0.0f }, { 100.0f, 0.0f } };
    ek_phys2d_shape_create_segment(c->world, ground, NULL, &segment);
  }
  EK_MEM_ZERO(s->bodies, sizeof(s->bodies));
  EK_MEM_ZERO(s->bullets, sizeof(s->bullets));
  s->shape_type = VSTACK_BOX;
  s->row_count = 12;
  s->column_count = 1;
  s->bullet_count = 1;
  s->bullet_type = VSTACK_CIRCLE;
  vertical_stack_create_stacks(c);
}

static void vertical_stack_key(demo_ctx_t *c, s32 key) {
  if (key == 'B') vertical_stack_fire_bullets(c);
}

static const c8 *const VSTACK_SHAPES[] = { "Circle", "Box" };
enum { VSTACK_P_SHAPE, VSTACK_P_ROWS, VSTACK_P_COLUMNS, VSTACK_P_BULLETS, VSTACK_P_BULLET_SHAPE, VSTACK_P_FIRE, VSTACK_P_DESTROY, VSTACK_P_RESET };
static const demo_param_t VSTACK_PARAMS[] = {
  DEMO_PARAM_CHOICE(vertical_stack_t, shape_type, "Shape", VSTACK_SHAPES),
  DEMO_PARAM_S32(vertical_stack_t, row_count, "Rows", 1, VSTACK_MAX_ROWS),
  DEMO_PARAM_S32(vertical_stack_t, column_count, "Columns", 1, VSTACK_MAX_COLUMNS),
  DEMO_PARAM_S32(vertical_stack_t, bullet_count, "Bullets", 1, VSTACK_MAX_BULLETS),
  DEMO_PARAM_CHOICE(vertical_stack_t, bullet_type, "Bullet Shape", VSTACK_SHAPES),
  DEMO_PARAM_BUTTON("Fire Bullets"),
  DEMO_PARAM_BUTTON("Destroy Body"),
  DEMO_PARAM_BUTTON("Reset Stack"),
};

static void vertical_stack_changed(demo_ctx_t *c, u32 param) {
  switch (param) {
  case VSTACK_P_FIRE: vertical_stack_destroy_bullets(c); vertical_stack_fire_bullets(c); break;
  case VSTACK_P_DESTROY: vertical_stack_destroy_body(c); break;
  case VSTACK_P_SHAPE: case VSTACK_P_ROWS: case VSTACK_P_COLUMNS: case VSTACK_P_RESET:
    vertical_stack_destroy_bullets(c);
    vertical_stack_create_stacks(c);
    break;
  default: break;
  }
}

static const demo_def_t DEMO_VERTICAL_STACK = {
  .category = "Stacking", .name = "Vertical Stack", .help = "B fires bullets. Without continuous collision a bullet\ncan push a box through the wall.",
  .keys = "B", .state_size = sizeof(vertical_stack_t), .create = vertical_stack_create, .key = vertical_stack_key,
  .changed = vertical_stack_changed, .params = DEMO_PARAMS(VSTACK_PARAMS),
};
