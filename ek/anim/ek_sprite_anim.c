// Sprite sheets and clips (ek_sprite_anim.h).

ek_rect_t ek_sheet_cell(const ek_sheet_t *sheet, u32 cell) {
  u32 columns = EK_MAX(sheet->columns, 1u);
  return (ek_rect_t){ (f32)(sheet->margin + (cell % columns) * (sheet->cell_width + sheet->spacing)),
                      (f32)(sheet->margin + (cell / columns) * (sheet->cell_height + sheet->spacing)),
                      (f32)sheet->cell_width, (f32)sheet->cell_height };
}

static f32 ek_sprite_frame_seconds(const ek_sprite_clip_t *clip, u32 frame) {
  f32 s = clip->seconds ? clip->seconds[frame] : 1.0f / (clip->fps > 0.0f ? clip->fps : 10.0f);
  return EK_MAX(s, 0.001f); // a frame always takes some time, so a loop always ends
}

// Steps in one pass over the clip, and the frame each shows: ping-pong goes 0 1 2 3 2 1.
static u32 ek_sprite_clip_steps(const ek_sprite_clip_t *clip) {
  return clip->mode == EK_CLIP_PING_PONG && clip->count > 2u ? clip->count * 2u - 2u : clip->count;
}

static u32 ek_sprite_step_frame(const ek_sprite_clip_t *clip, u32 step) {
  return step < clip->count ? step : clip->count * 2u - 2u - step;
}

f32 ek_sprite_clip_length(const ek_sprite_clip_t *clip) {
  f32 total = 0.0f;
  for (u32 i = 0; i < ek_sprite_clip_steps(clip); i++) total += ek_sprite_frame_seconds(clip, ek_sprite_step_frame(clip, i));
  return total;
}

void ek_sprite_player_play(ek_sprite_player_t *p, u32 clip, bool restart) {
  if (p->clip == clip && !restart) return;
  *p = (ek_sprite_player_t){ .clip = clip, .speed = p->speed };
}

u32 ek_sprite_player_update(ek_sprite_player_t *p, const ek_sprite_clip_t *clips, u32 clip_count, f32 dt) {
  p->entered = 0;
  if (p->clip >= clip_count || !clips[p->clip].count) return 0;
  const ek_sprite_clip_t *clip = &clips[p->clip];
  u32 steps = ek_sprite_clip_steps(clip);
  // Where it was, before moving on: the step its time is in.
  u32 step = 0;
  f32 into = p->time;
  while (step + 1u < steps) {
    f32 s = ek_sprite_frame_seconds(clip, ek_sprite_step_frame(clip, step));
    if (into < s) break;
    into -= s;
    step++;
  }
  if (!p->started) p->entered |= 1u; // frame 0
  p->started = true;
  if (!p->done) {
    f32 move = EK_MAX(dt * (p->speed == 0.0f ? 1.0f : p->speed), 0.0f);
    if (clip->mode != EK_CLIP_ONCE) { // passes nobody sees
      f32 length = ek_sprite_clip_length(clip);
      if (move > length * 2.0f) move -= ek_floorf(move / length - 1.0f) * length;
    }
    p->time += move;
    into += move;
    for (;;) {
      f32 s = ek_sprite_frame_seconds(clip, ek_sprite_step_frame(clip, step));
      if (into < s) break;
      if (step + 1u == steps) {
        if (clip->mode == EK_CLIP_ONCE) {
          p->done = true;
          break;
        }
        p->time = into - s;
        step = 0;
      } else {
        step++;
      }
      into -= s;
      u32 frame = ek_sprite_step_frame(clip, step);
      if (frame < 64u) p->entered |= 1ull << frame;
    }
  }
  p->frame = ek_sprite_step_frame(clip, step);
  return clip->cells ? clip->cells[p->frame] : clip->first + p->frame;
}
