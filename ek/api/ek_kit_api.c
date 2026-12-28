// ek.h's game kit: the pure modules (actions, sprite sheets, tilemaps,
// particles, trails) on the engine's input and draws. Unity fragment after
// ek_shapes_api.c.

void ek_actions_update(ek_t *e, ek_actions_t *map) { ek_actions_apply(map, &e->input, e->frame_dt); }

sp_str_t ek_bind_label(ek_t *e, ek_arena_t *arena, ek_bind_t bind) {
  static const c8 *const mouse[] = { "Left mouse", "Right mouse", "Middle mouse", "Mouse back", "Mouse forward" };
  static const c8 *const axes[][2] = { { "Left stick left", "Left stick right" }, { "Left stick up", "Left stick down" },
                                       { "Right stick left", "Right stick right" }, { "Right stick up", "Right stick down" } };
  static const c8 *const wheel[][2] = { { "Wheel down", "Wheel up" }, { "Wheel left", "Wheel right" } };
  const c8 *label = "";
  ek_pad_kind_t kind = EK_PAD_KIND_UNKNOWN;
  for (u32 p = EK_PAD_SLOTS; p--;) {
    if (e->input.pads[p].connected) kind = e->input.pads[p].kind;
  }
  if (bind.kind == EK_BIND_KEY && bind.code < EK_KEY_COUNT) label = ek_key_label(e, (ek_key_t)bind.code);
  if (bind.kind == EK_BIND_MOUSE && bind.code < EK_ARRAY_COUNT(mouse)) label = mouse[bind.code];
  if (bind.kind == EK_BIND_PAD && bind.code < EK_PAD_BUTTON_COUNT) label = ek_pad_button_label(kind, (ek_pad_button_t)bind.code);
  if (bind.kind == EK_BIND_WHEEL && bind.code < 2u) label = wheel[bind.code][bind.sign > 0];
  if (bind.kind == EK_BIND_AXIS) {
    if (bind.code < EK_ARRAY_COUNT(axes)) label = axes[bind.code][bind.sign > 0];
    else if (bind.code == EK_PAD_AXIS_LEFT_TRIGGER) label = ek_pad_button_label(kind, EK_PAD_LEFT_TRIGGER);
    else if (bind.code == EK_PAD_AXIS_RIGHT_TRIGGER) label = ek_pad_button_label(kind, EK_PAD_RIGHT_TRIGGER);
    else if (bind.code < EK_PAD_AXIS_COUNT) label = ek_pad_axis_name((ek_pad_axis_t)bind.code);
  }
  sp_str_t s = sp_cstr_as_str(label);
  return (sp_str_t){ .data = ek_arena_cstr(arena, s), .len = s.len };
}

void ek_draw_sprite(ek_t *e, ek_texture_t texture, const ek_sheet_t *sheet, u32 cell, ek_vec2_t position, ek_vec2_t scale,
                    f32 rotation, ek_color_t tint) {
  ek_rect_t src = ek_sheet_cell(sheet, cell);
  if (scale.x == 0.0f) scale.x = 1.0f;
  if (scale.y == 0.0f) scale.y = 1.0f;
  f32 w = src.width * ek_absf(scale.x), h = src.height * ek_absf(scale.y);
  if (scale.x < 0.0f) src.width = -src.width;
  if (scale.y < 0.0f) src.height = -src.height;
  ek_draw_texture_pro(e, texture, src, (ek_rect_t){ position.x, position.y, w, h }, (ek_vec2_t){ w * 0.5f, h * 0.5f }, rotation, tint);
}

void ek_draw_tilemap(ek_t *e, ek_texture_t texture, const ek_sheet_t *sheet, const ek_tilemap_t *map, ek_rect_t view, ek_color_t tint) {
  s32 x0 = 0, y0 = 0, x1 = (s32)map->width - 1, y1 = (s32)map->height - 1;
  if (view.width > 0.0f && view.height > 0.0f) {
    s32 ax, ay, bx, by;
    ek_tilemap_at(map, (ek_vec2_t){ view.x, view.y }, &ax, &ay);
    ek_tilemap_at(map, (ek_vec2_t){ view.x + view.width, view.y + view.height }, &bx, &by);
    x0 = EK_MAX(x0, ax);
    y0 = EK_MAX(y0, ay);
    x1 = EK_MIN(x1, bx);
    y1 = EK_MIN(y1, by);
  }
  for (s32 y = y0; y <= y1; y++) {
    for (s32 x = x0; x <= x1; x++) {
      u32 tile = ek_tilemap_get(map, x, y), cell = tile & EK_TILE_CELL_MASK;
      if (!cell) continue;
      ek_rect_t src = ek_sheet_cell(sheet, cell - 1u), dst = ek_tilemap_rect(map, x, y);
      bool flip_x = tile & EK_TILE_FLIP_X, flip_y = tile & EK_TILE_FLIP_Y;
      if (tile & EK_TILE_TRANSPOSE) { // a quarter turn clockwise of the tile mirrored: the same as the swap, then the flips
        if (flip_y) src.width = -src.width;
        if (!flip_x) src.height = -src.height;
        f32 half = dst.width * 0.5f;
        ek_draw_texture_pro(e, texture, src, (ek_rect_t){ dst.x + half, dst.y + half, dst.width, dst.height }, (ek_vec2_t){ half, half }, 90.0f, tint);
        continue;
      }
      if (flip_x) src.width = -src.width;
      if (flip_y) src.height = -src.height;
      ek_draw_texture_rect(e, texture, src, dst, tint);
    }
  }
}

#define EK_PARTICLES_DRAW_BLOCK 512u

typedef struct {
  ek_t *e;
  const ek_particles_t *p;
  const ek_emitter_t *how;
  const ek_sheet_t *sheet;
  ek_texture_t texture;
  ek_rect_t whole;
} ek_particles_draw_t;

static void ek_particles_draw_block(void *ctx, u64 index) {
  const ek_particles_draw_t *d = ctx;
  u32 end = EK_MIN(((u32)index + 1u) * EK_PARTICLES_DRAW_BLOCK, d->p->count);
  for (u32 i = (u32)index * EK_PARTICLES_DRAW_BLOCK; i < end; i++) {
    const ek_particle_t *q = &d->p->items[i];
    f32 size = ek_particle_size(q, d->how);
    ek_color_t color = ek_particle_color(q, d->how);
    if (size <= 0.0f || !color.a) continue;
    if (!d->texture.v) {
      ek_draw_circle(d->e, (ek_vec2_t){ q->position.x, q->position.y }, size * 0.5f, color);
      continue;
    }
    ek_rect_t src = d->sheet ? ek_sheet_cell(d->sheet, ek_particle_frame(q, d->how)) : d->whole;
    f32 h = src.width > 0.0f ? size * src.height / src.width : size;
    ek_draw_texture_pro(d->e, d->texture, src, (ek_rect_t){ q->position.x, q->position.y, size, h }, (ek_vec2_t){ size * 0.5f, h * 0.5f }, q->angle, color);
  }
}

static void ek_particles_draw_block_3d(void *ctx, u64 index) {
  const ek_particles_draw_t *d = ctx;
  u32 end = EK_MIN(((u32)index + 1u) * EK_PARTICLES_DRAW_BLOCK, d->p->count);
  for (u32 i = (u32)index * EK_PARTICLES_DRAW_BLOCK; i < end; i++) {
    const ek_particle_t *q = &d->p->items[i];
    f32 size = ek_particle_size(q, d->how);
    ek_color_t color = ek_particle_color(q, d->how);
    if (size <= 0.0f || !color.a) continue;
    ek_rect_t src = d->sheet ? ek_sheet_cell(d->sheet, ek_particle_frame(q, d->how)) : d->whole;
    f32 h = src.width > 0.0f ? size * src.height / src.width : size;
    ek_draw_billboard_pro(d->e, d->texture, src, q->position, (ek_vec3_t){0}, (ek_vec2_t){ size, h }, (ek_vec2_t){0}, q->angle, color);
  }
}

static void ek_particles_draw(ek_t *e, const ek_particles_t *p, const ek_emitter_t *how, ek_texture_t texture, const ek_sheet_t *sheet,
                              ek_lane_task_fn_t *block) {
  ek_particles_draw_t d = { e, p, how, sheet, texture, { 0, 0, (f32)ek_texture_width(e, texture), (f32)ek_texture_height(e, texture) } };
  u32 blocks = (p->count + EK_PARTICLES_DRAW_BLOCK - 1u) / EK_PARTICLES_DRAW_BLOCK;
  if (blocks > 4u && ek_lane_can_assist()) ek_lane_assist(block, &d, blocks);
  else for (u32 b = 0; b < blocks; b++) block(&d, b);
}

void ek_draw_particles(ek_t *e, const ek_particles_t *p, const ek_emitter_t *how, ek_texture_t texture, const ek_sheet_t *sheet) {
  ek_particles_draw(e, p, how, texture, sheet, ek_particles_draw_block);
}

void ek_draw_particles_3d(ek_t *e, const ek_particles_t *p, const ek_emitter_t *how, ek_texture_t texture, const ek_sheet_t *sheet) {
  if (texture.v) ek_particles_draw(e, p, how, texture, sheet, ek_particles_draw_block_3d);
}

void ek_draw_trail(ek_t *e, const ek_trail_t *trail, f32 life, f32 width, ek_color_t color, ek_color_t color_end) {
  if (trail->count < 2u || !(life > 0.0f)) return;
  ek_vec2_t left = {0}, right = {0};
  for (u32 i = 0; i < trail->count; i++) {
    f32 age;
    ek_vec3_t p = ek_trail_point(trail, i, &age);
    ek_vec3_t a = ek_trail_point(trail, i ? i - 1u : 0u, NULL), b = ek_trail_point(trail, EK_MIN(i + 1u, trail->count - 1u), NULL);
    f32 dx = b.x - a.x, dy = b.y - a.y, len = ek_sqrtf(dx * dx + dy * dy);
    f32 t = 1.0f - EK_CLAMP(age / life, 0.0f, 1.0f); // 1 at the head
    f32 half = width * 0.5f * t * (i ? 1.0f : 0.0f);
    ek_vec2_t n = len > 1e-6f ? (ek_vec2_t){ -dy / len * half, dx / len * half } : (ek_vec2_t){0};
    ek_vec2_t l = { p.x + n.x, p.y + n.y }, r = { p.x - n.x, p.y - n.y };
    if (i) ek_draw_quad(e, left, l, r, right, ek_tween_color(color_end, color, t));
    left = l;
    right = r;
  }
}
