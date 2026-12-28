// The mixer: voices read their sources through a window of float frames,
// resample into a block, and add into their bus with ramped gains; buses run
// their effects and fold into their parents, children first; the master
// clamps and goes out. See ek_audio.h for the threading contract.

typedef struct {
  u32 handle; // 0: free
  u8 source;  // ek_mix_source_t
  bool loop;
  bool paused;   // silent, position kept
  bool pausing;  // fading out to a pause
  bool stopping; // fading out to the end
  bool src_done; // the source ran out: the window holds silence after win_end
  u16 bus;
  u32 channels;  // of the window: 1 or 2
  const ek_audio_sound_t *sound;
  ek_audio_decoder_t *decoder;
  ek_mix_stream_t *stream;
  ek_audio_fn_t *fn;
  void *user;
  bool game_cb;
  u32 src_rate;
  u64 src_frames; // the source's length (sounds)
  u64 src_next;   // the source frame the next fill reads
  u64 loop_start, loop_end;
  u64 at;         // start at this clock frame
  f32 gain, pan, pitch;
  bool spatial;
  f32 space_gain, space_pan, space_pitch;
  u64 step;       // 32.32 window frames per output frame
  f32 cur[2], target[2], inc[2];
  u32 ramp;       // frames left on the gain ramp
  f64 cursor;     // source frame playing, for the status
  u32 win_len;    // frames in win
  u32 win_end;    // with src_done: the first frame past the source's end
  u64 pos;        // 32.32 into win; win[pos - 1] is history for the interpolator
  f32 win[EK_MIXER_WINDOW * 2];
} ek_mix_voice_t;

typedef struct {
  bool alive;
  bool muted;
  u16 parent;
  f32 gain, cur, inc;
  u32 ramp;
  f32 lp_a;     // one-pole coefficient; 1: off
  f32 lp_y[2];
  ek_audio_fn_t *effect;
  void *user;
  bool game_cb;
  f32 buf[EK_MIXER_BLOCK * 2];
} ek_mix_bus_t;

struct ek_mixer {
  u32 rate;
  u32 declick; // frames
  // The command ring: lane 0 writes at head_local and publishes head; the
  // audio thread applies up to head and publishes tail.
  ek_mix_cmd_t ring[EK_MIXER_COMMANDS];
  u32 head_local;
  sp_atomic_u32_t head;
  sp_atomic_u32_t tail;
  // Status for lane 0.
  sp_atomic_u32_t ended[EK_MIXER_VOICES];
  sp_atomic_u64_t frames[EK_MIXER_VOICES];
  sp_atomic_u64_t clock;
  sp_atomic_u32_t peak[2];
  // The audio thread's own.
  u64 now;
  ek_mix_voice_t voices[EK_MIXER_VOICES];
  ek_mix_bus_t buses[EK_MIXER_BUSES];
  u16 bus_order[EK_MIXER_BUSES]; // alive buses but the master, deepest first
  u32 bus_order_count;
  ek_mix_stream_t streams[EK_MIXER_STREAMS];
  f32 tmp[EK_MIXER_BLOCK * 2];   // a voice's block before gains
  s16 conv[EK_MIXER_WINDOW * 2]; // decoded frames before they become floats
  f32 peak_acc[2];
};

ek_mixer_t *ek_mixer_create(ek_arena_t *arena, u32 rate) {
  ek_mixer_t *m = ek_arena_push(arena, sizeof(ek_mixer_t), 64);
  if (!m) return NULL;
  m->rate = rate ? rate : 48000;
  m->declick = (u32)((f32)m->rate * EK_MIXER_DECLICK);
  m->buses[0] = (ek_mix_bus_t){ .alive = true, .gain = 1.0f, .cur = 1.0f, .lp_a = 1.0f };
  return m;
}

u32 ek_mixer_rate(const ek_mixer_t *m) {
  return m->rate;
}

// ---------------------------------------------------------------------------
// Lane 0: commands and status

bool ek_mixer_push(ek_mixer_t *m, const ek_mix_cmd_t *cmd) {
  u32 tail = sp_atomic_u32_load(&m->tail, SP_ATOMIC_ACQUIRE);
  if (m->head_local - tail >= EK_MIXER_COMMANDS) return false;
  m->ring[m->head_local & (EK_MIXER_COMMANDS - 1u)] = *cmd;
  m->head_local++;
  return true;
}

void ek_mixer_publish(ek_mixer_t *m) {
  sp_atomic_u32_store(&m->head, m->head_local, SP_ATOMIC_RELEASE);
}

u32 ek_mixer_pushed(const ek_mixer_t *m) {
  return m->head_local;
}

u32 ek_mixer_applied(ek_mixer_t *m) {
  return sp_atomic_u32_load(&m->tail, SP_ATOMIC_ACQUIRE);
}

ek_mix_stream_t *ek_mixer_stream(ek_mixer_t *m, u32 slot) {
  return slot < EK_MIXER_STREAMS ? &m->streams[slot] : NULL;
}

u32 ek_mixer_voice_ended(ek_mixer_t *m, u32 slot) {
  return slot < EK_MIXER_VOICES ? sp_atomic_u32_load(&m->ended[slot], SP_ATOMIC_ACQUIRE) : 0;
}

u64 ek_mixer_voice_frame(ek_mixer_t *m, u32 slot) {
  return slot < EK_MIXER_VOICES ? sp_atomic_u64_load(&m->frames[slot], SP_ATOMIC_RELAXED) : 0;
}

u64 ek_mixer_clock(ek_mixer_t *m) {
  return sp_atomic_u64_load(&m->clock, SP_ATOMIC_ACQUIRE);
}

f32 ek_mixer_peak(ek_mixer_t *m, u32 channel) {
  u32 bits = sp_atomic_u32_load(&m->peak[channel & 1u], SP_ATOMIC_RELAXED);
  f32 v;
  EK_MEM_COPY(&v, &bits, sizeof(v));
  return v;
}

void ek_mixer_pan_mono(f32 pan, f32 *left, f32 *right) {
  // θ from 0 (left) to π/2 (right); √2 makes the centre unity on both sides,
  // and cos² + sin² keeps the power the same wherever the sound sits.
  if (pan == 0.0f) { // exactly unity: √2 cos(π/4) isn't, in floats
    *left = *right = 1.0f;
    return;
  }
  f32 theta = (EK_CLAMP(pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
  *left = 1.41421356f * ek_cosf(theta);
  *right = 1.41421356f * ek_sinf(theta);
}

// ---------------------------------------------------------------------------
// Voices

static void ek_mix_targets(ek_mix_voice_t *v) {
  f32 g = (v->stopping || v->pausing || v->paused) ? 0.0f : EK_MAX(v->gain, 0.0f);
  f32 l, r, pan = v->pan;
  if (v->spatial) {
    g *= v->space_gain;
    pan += v->space_pan;
  }
  if (v->channels == 1) {
    ek_mixer_pan_mono(pan, &l, &r);
  } else { // balance: the far side fades out
    f32 p = EK_CLAMP(pan, -1.0f, 1.0f);
    l = p > 0.0f ? 1.0f - p : 1.0f;
    r = p < 0.0f ? 1.0f + p : 1.0f;
  }
  v->target[0] = g * l;
  v->target[1] = g * r;
}

// Heads for the targets over frames (0: there at once).
static void ek_mix_ramp(ek_mix_voice_t *v, u32 frames) {
  ek_mix_targets(v);
  if (!frames) {
    v->cur[0] = v->target[0];
    v->cur[1] = v->target[1];
    v->ramp = 0;
    return;
  }
  v->inc[0] = (v->target[0] - v->cur[0]) / (f32)frames;
  v->inc[1] = (v->target[1] - v->cur[1]) / (f32)frames;
  v->ramp = frames;
}

static void ek_mix_step(ek_mixer_t *m, ek_mix_voice_t *v) {
  if (v->source == EK_MIX_SOURCE_FN) return;
  f32 pitch = v->pitch > 0.0f ? v->pitch : 1.0f;
  if (v->spatial) pitch *= v->space_pitch;
  if (pitch == 1.0f && v->src_rate == m->rate) {
    v->step = 1ull << 32; // exact: the copy path
    return;
  }
  f64 ratio = (f64)pitch * (f64)v->src_rate / (f64)m->rate;
  ratio = EK_CLAMP(ratio, 1.0 / 65536.0, (f64)EK_MIXER_MAX_STEP);
  v->step = (u64)(ratio * 4294967296.0);
}

// Restarts the window at a source frame: one frame of silence as history.
static void ek_mix_seek(ek_mix_voice_t *v, u64 frame) {
  v->src_done = false;
  v->win_len = 1;
  v->win[0] = v->win[1] = 0.0f;
  v->pos = 1ull << 32;
  if (v->source == EK_MIX_SOURCE_SOUND) {
    frame = EK_MIN(frame, v->src_frames);
    if (v->decoder && !ek_audio_decoder_seek(v->decoder, frame)) frame = v->src_frames;
  }
  v->src_next = frame;
  v->cursor = (f64)frame;
}

static void ek_mix_end(ek_mixer_t *m, u32 slot) {
  ek_mix_voice_t *v = &m->voices[slot];
  sp_atomic_u32_store(&m->ended[slot], v->handle, SP_ATOMIC_RELEASE);
  v->handle = 0;
}

// Where the source stops (or wraps): the loop's end, or the sound's.
static u64 ek_mix_src_end(const ek_mix_voice_t *v) {
  return v->loop && v->loop_end > v->loop_start ? EK_MIN(v->loop_end, v->src_frames) : v->src_frames;
}

static void ek_mix_to_float(f32 *dst, const s16 *src, u32 samples) {
  for (u32 i = 0; i < samples; i++) dst[i] = (f32)src[i] * (1.0f / 32768.0f);
}

// Reads up to want frames of the source into dst (the window's channels),
// stopping at the loop end; fewer when the source has no more yet.
static u32 ek_mix_read(ek_mixer_t *m, ek_mix_voice_t *v, f32 *dst, u32 want) {
  u32 ch = v->channels;
  if (v->source == EK_MIX_SOURCE_STREAM) {
    ek_mix_stream_t *s = v->stream;
    u32 read = sp_atomic_u32_load(&s->read, SP_ATOMIC_RELAXED);
    u32 have = sp_atomic_u32_load(&s->write, SP_ATOMIC_ACQUIRE) - read;
    u32 n = EK_MIN(have, want);
    for (u32 i = 0; i < n; i++) {
      const f32 *f = s->data + (u64)((read + i) & (s->capacity - 1u)) * ch;
      dst[i * ch] = f[0];
      if (ch == 2) dst[i * ch + 1] = f[1];
    }
    sp_atomic_u32_store(&s->read, read + n, SP_ATOMIC_RELEASE);
    return n;
  }
  u64 end = ek_mix_src_end(v);
  if (v->src_next >= end) return 0;
  u32 n = (u32)EK_MIN((u64)want, end - v->src_next);
  if (!v->decoder) {
    ek_mix_to_float(dst, v->sound->pcm + v->src_next * ch, n * ch);
  } else {
    n = ek_audio_decoder_read(v->decoder, m->conv, n);
    ek_mix_to_float(dst, m->conv, n * ch);
  }
  v->src_next += n;
  return n;
}

// Slides the window to the voice's position (keeping one frame of history)
// and fills the rest from the source: loops wrap here, so the interpolator
// sees a continuous signal across the seam.
static void ek_mix_fill(ek_mixer_t *m, ek_mix_voice_t *v) {
  u32 ch = v->channels;
  u32 i = (u32)(v->pos >> 32);
  u32 drop = i ? i - 1u : 0;
  drop = EK_MIN(drop, v->win_len);
  if (drop) {
    EK_MEM_MOVE(v->win, v->win + (u64)drop * ch, (u64)(v->win_len - drop) * ch * sizeof(f32));
    v->win_len -= drop;
    v->pos -= (u64)drop << 32;
    v->win_end = v->win_end > drop ? v->win_end - drop : 0;
  }
  bool wrapped = false; // a wrap that read nothing since: an empty loop, stop
  while (v->win_len < EK_MIXER_WINDOW) {
    u32 want = EK_MIXER_WINDOW - v->win_len;
    f32 *dst = v->win + (u64)v->win_len * ch;
    if (v->src_done) {
      EK_MEM_ZERO(dst, (u64)want * ch * sizeof(f32));
      v->win_len = EK_MIXER_WINDOW;
      break;
    }
    u32 got = ek_mix_read(m, v, dst, want);
    v->win_len += got;
    if (got == want) break;
    if (got) wrapped = false;
    if (v->source == EK_MIX_SOURCE_STREAM) { // the game is behind: silence, and carry on
      EK_MEM_ZERO(dst + (u64)got * ch, (u64)(want - got) * ch * sizeof(f32));
      v->win_len = EK_MIXER_WINDOW;
      break;
    }
    u64 end = ek_mix_src_end(v);
    u64 restart = v->loop_start < end ? v->loop_start : 0;
    if (v->loop && v->src_next >= end && restart < end && !wrapped &&
        (!v->decoder || ek_audio_decoder_seek(v->decoder, restart))) {
      v->src_next = restart;
      wrapped = true;
      continue;
    }
    v->src_done = true;
    v->win_end = v->win_len;
  }
}

// count frames at the voice's pitch into out (its channels).
static void ek_mix_resample(ek_mixer_t *m, ek_mix_voice_t *v, f32 *out, u32 count) {
  u32 ch = v->channels;
  u64 step = v->step;
  while (count) {
    // Every tap (i - 1 .. i + 2) inside the window: pos + (k - 1) step < (win_len - 2) << 32.
    u64 limit = v->win_len > 2 ? (u64)(v->win_len - 2u) << 32 : 0;
    u32 k = 0;
    if (v->pos < limit) k = (u32)EK_MIN((u64)count, (limit - 1u - v->pos) / step + 1u);
    if (!k) {
      ek_mix_fill(m, v);
      continue;
    }
    u64 pos = v->pos;
    if (step == (1ull << 32) && (pos & 0xFFFFFFFFu) == 0) {
      EK_MEM_COPY(out, v->win + (pos >> 32) * ch, (u64)k * ch * sizeof(f32));
    } else if (ch == 1) {
      const f32 *w = v->win;
      for (u32 j = 0; j < k; j++, pos += step) {
        u64 i = pos >> 32;
        f32 t = (f32)(u32)pos * (1.0f / 4294967296.0f);
        f32 x0 = w[i - 1], x1 = w[i], x2 = w[i + 1], x3 = w[i + 2];
        // 4-point cubic Hermite (Catmull-Rom)
        f32 c1 = 0.5f * (x2 - x0);
        f32 c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
        f32 c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
        out[j] = ((c3 * t + c2) * t + c1) * t + x1;
      }
    } else {
      const f32 *w = v->win;
      for (u32 j = 0; j < k; j++, pos += step) {
        u64 i = (pos >> 32) * 2u;
        f32 t = (f32)(u32)pos * (1.0f / 4294967296.0f);
        for (u32 c = 0; c < 2; c++) {
          f32 x0 = w[i - 2 + c], x1 = w[i + c], x2 = w[i + 2 + c], x3 = w[i + 4 + c];
          f32 c1 = 0.5f * (x2 - x0);
          f32 c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
          f32 c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
          out[j * 2 + c] = ((c3 * t + c2) * t + c1) * t + x1;
        }
      }
    }
    v->pos += (u64)k * step;
    out += (u64)k * ch;
    count -= k;
  }
}

// Adds count frames of src (the voice's channels) into dst (stereo) at the
// voice's gains, ramping first.
static void ek_mix_add(ek_mix_voice_t *v, f32 *dst, const f32 *src, u32 count) {
  u32 ch = v->channels;
  u32 j = 0;
  if (v->ramp) {
    u32 r = EK_MIN(count, v->ramp);
    f32 l = v->cur[0], rr = v->cur[1];
    for (; j < r; j++) {
      l += v->inc[0];
      rr += v->inc[1];
      f32 a = src[j * ch], b = ch == 2 ? src[j * ch + 1] : a;
      dst[j * 2] += a * l;
      dst[j * 2 + 1] += b * rr;
    }
    v->ramp -= r;
    if (v->ramp) {
      v->cur[0] = l;
      v->cur[1] = rr;
    } else {
      v->cur[0] = v->target[0];
      v->cur[1] = v->target[1];
    }
  }
  f32 l = v->cur[0], r = v->cur[1];
  if (l == 0.0f && r == 0.0f) return;
  if (ch == 1) {
    for (; j < count; j++) {
      dst[j * 2] += src[j] * l;
      dst[j * 2 + 1] += src[j] * r;
    }
  } else {
    for (; j < count; j++) {
      dst[j * 2] += src[j * 2] * l;
      dst[j * 2 + 1] += src[j * 2 + 1] * r;
    }
  }
}

static void ek_mix_voice(ek_mixer_t *m, u32 slot, u32 count) {
  ek_mix_voice_t *v = &m->voices[slot];
  if (v->paused) return;
  u32 offset = 0;
  if (v->at > m->now) {
    if (v->at >= m->now + count) return;
    offset = (u32)(v->at - m->now);
  }
  u32 n = count - offset;
  u32 bus = v->bus < EK_MIXER_BUSES && m->buses[v->bus].alive ? v->bus : 0;
  f32 *dst = m->buses[bus].buf + (u64)offset * 2;
  if (v->source == EK_MIX_SOURCE_FN) {
    EK_MEM_ZERO(m->tmp, (u64)n * 2 * sizeof(f32));
    v->fn(v->user, m->tmp, n, m->rate);
    ek_mix_add(v, dst, m->tmp, n);
    v->cursor += (f64)n;
  } else {
    ek_mix_resample(m, v, m->tmp, n);
    ek_mix_add(v, dst, m->tmp, n);
    v->cursor += (f64)n * (f64)v->step / 4294967296.0;
    if (v->loop && v->src_frames) {
      f64 end = (f64)ek_mix_src_end(v);
      f64 start = (f64)EK_MIN(v->loop_start, v->src_frames);
      while (v->cursor >= end && end > start) v->cursor -= end - start;
    }
  }
  if (v->ramp == 0 && v->stopping) {
    ek_mix_end(m, slot);
    return;
  }
  if (v->ramp == 0 && v->pausing) {
    v->pausing = false;
    v->paused = true;
  }
  if (v->src_done && (v->pos >> 32) >= v->win_end) ek_mix_end(m, slot);
}

// ---------------------------------------------------------------------------
// Buses

// Children before parents: deepest first, then by slot (a stable order).
static void ek_mix_bus_order(ek_mixer_t *m) {
  u32 depth[EK_MIXER_BUSES] = {0};
  m->bus_order_count = 0;
  for (u32 b = 1; b < EK_MIXER_BUSES; b++) {
    if (!m->buses[b].alive) continue;
    u32 d = 0;
    for (u32 p = b; p && d < EK_MIXER_BUSES; p = m->buses[p].parent) d++;
    depth[b] = d;
    m->bus_order[m->bus_order_count++] = (u16)b;
  }
  for (u32 i = 1; i < m->bus_order_count; i++) { // insertion sort: 31 at most
    u16 b = m->bus_order[i];
    u32 j = i;
    for (; j > 0 && depth[m->bus_order[j - 1]] < depth[b]; j--) m->bus_order[j] = m->bus_order[j - 1];
    m->bus_order[j] = b;
  }
}

static void ek_mix_bus_gain(ek_mixer_t *m, ek_mix_bus_t *b, u32 ramp) {
  f32 target = b->muted ? 0.0f : EK_MAX(b->gain, 0.0f);
  if (!ramp) ramp = m->declick;
  b->inc = (target - b->cur) / (f32)ramp;
  b->ramp = ramp;
}

// Effect, low-pass and gain, in place.
static void ek_mix_bus_run(ek_mixer_t *m, ek_mix_bus_t *b, u32 count) {
  if (b->effect) b->effect(b->user, b->buf, count, m->rate);
  if (b->lp_a < 1.0f) {
    f32 a = b->lp_a, yl = b->lp_y[0], yr = b->lp_y[1];
    for (u32 j = 0; j < count; j++) {
      yl += a * (b->buf[j * 2] - yl);
      yr += a * (b->buf[j * 2 + 1] - yr);
      b->buf[j * 2] = yl;
      b->buf[j * 2 + 1] = yr;
    }
    b->lp_y[0] = yl;
    b->lp_y[1] = yr;
  }
  u32 j = 0;
  if (b->ramp) {
    u32 r = EK_MIN(count, b->ramp);
    f32 g = b->cur;
    for (; j < r; j++) {
      g += b->inc;
      b->buf[j * 2] *= g;
      b->buf[j * 2 + 1] *= g;
    }
    b->ramp -= r;
    b->cur = b->ramp ? g : (b->muted ? 0.0f : EK_MAX(b->gain, 0.0f));
  }
  f32 g = b->cur;
  if (g != 1.0f) {
    for (; j < count; j++) {
      b->buf[j * 2] *= g;
      b->buf[j * 2 + 1] *= g;
    }
  }
}

// ---------------------------------------------------------------------------
// Commands

static void ek_mix_apply(ek_mixer_t *m, const ek_mix_cmd_t *c) {
  ek_mix_voice_t *v = c->slot < EK_MIXER_VOICES ? &m->voices[c->slot] : NULL;
  bool live = v && v->handle && v->handle == c->handle;
  ek_mix_bus_t *b = c->slot < EK_MIXER_BUSES ? &m->buses[c->slot] : NULL;
  switch ((ek_mix_op_t)c->op) {
    case EK_MIX_PLAY: {
      if (!v) break;
      const ek_mix_play_t *p = &c->play.params;
      if (v->handle) ek_mix_end(m, c->slot); // lane 0 reuses only ended slots; be safe anyway
      *v = (ek_mix_voice_t){
        .handle = c->handle,
        .source = c->source,
        .loop = p->loop,
        .paused = p->paused,
        .bus = p->bus,
        .gain = p->gain,
        .pan = p->pan,
        .pitch = p->pitch,
        .spatial = p->spatial,
        .space_gain = p->space_gain,
        .space_pan = p->space_pan,
        .space_pitch = p->space_pitch,
        .at = p->at,
        .loop_start = p->loop_start,
        .loop_end = p->loop_end,
      };
      if (c->source == EK_MIX_SOURCE_SOUND) {
        v->sound = c->play.sound;
        v->decoder = c->play.decoder;
        v->channels = v->sound->info.channels;
        v->src_rate = v->sound->info.rate;
        v->src_frames = v->sound->info.frames;
      } else if (c->source == EK_MIX_SOURCE_STREAM) {
        if (c->play.stream >= EK_MIXER_STREAMS || !m->streams[c->play.stream].data) {
          ek_mix_end(m, c->slot); // ends at once: the stream is gone
          break;
        }
        v->stream = &m->streams[c->play.stream];
        v->channels = v->stream->channels;
        v->src_rate = v->stream->rate;
        v->loop = false;
      } else {
        v->fn = c->play.fn;
        v->user = c->play.user;
        v->game_cb = c->play.game_cb;
        v->channels = 2;
        v->src_rate = m->rate;
      }
      ek_mix_step(m, v);
      ek_mix_seek(v, p->start);
      v->cur[0] = v->cur[1] = 0.0f;
      ek_mix_ramp(v, p->fade_in);
      break;
    }
    case EK_MIX_STOP:
      if (!live) break;
      if (v->paused) {
        ek_mix_end(m, c->slot);
        break;
      }
      v->stopping = true;
      ek_mix_ramp(v, c->ramp ? c->ramp : m->declick);
      break;
    case EK_MIX_PAUSE:
      if (!live || v->paused || v->stopping) break;
      v->pausing = true;
      ek_mix_ramp(v, m->declick);
      break;
    case EK_MIX_RESUME:
      if (!live || v->stopping) break;
      v->paused = v->pausing = false;
      ek_mix_ramp(v, m->declick);
      break;
    case EK_MIX_GAIN:
      if (!live) break;
      v->gain = c->value;
      if (!v->stopping && !v->pausing && !v->paused) ek_mix_ramp(v, c->ramp ? c->ramp : m->declick);
      break;
    case EK_MIX_PAN:
      if (!live) break;
      v->pan = c->value;
      if (!v->stopping && !v->pausing && !v->paused) ek_mix_ramp(v, m->declick);
      break;
    case EK_MIX_SPACE:
      if (!live) break;
      v->spatial = true;
      v->space_gain = c->play.params.space_gain;
      v->space_pan = c->play.params.space_pan;
      v->space_pitch = c->play.params.space_pitch;
      if (!v->stopping && !v->pausing && !v->paused) ek_mix_ramp(v, EK_MAX(v->ramp, m->declick));
      ek_mix_step(m, v);
      break;
    case EK_MIX_PITCH:
      if (!live) break;
      v->pitch = c->value;
      ek_mix_step(m, v);
      break;
    case EK_MIX_LOOP:
      if (live && v->source == EK_MIX_SOURCE_SOUND) v->loop = c->value != 0.0f;
      break;
    case EK_MIX_SEEK:
      if (live && v->source == EK_MIX_SOURCE_SOUND) ek_mix_seek(v, c->frame);
      break;
    case EK_MIX_BUS:
      if (!b || c->slot == 0) break;
      *b = (ek_mix_bus_t){ .alive = true, .parent = (u16)(c->handle < EK_MIXER_BUSES ? c->handle : 0),
                           .gain = 1.0f, .cur = 1.0f, .lp_a = 1.0f };
      ek_mix_bus_order(m);
      break;
    case EK_MIX_BUS_GAIN:
      if (!b || !b->alive) break;
      b->gain = c->value;
      ek_mix_bus_gain(m, b, c->ramp);
      break;
    case EK_MIX_BUS_MUTE:
      if (!b || !b->alive) break;
      b->muted = c->value != 0.0f;
      ek_mix_bus_gain(m, b, 0);
      break;
    case EK_MIX_BUS_LOWPASS:
      if (!b || !b->alive) break;
      if (c->value <= 0.0f || c->value >= 0.45f * (f32)m->rate) {
        b->lp_a = 1.0f;
      } else { // 1 - e^(-2π fc / rate)
        b->lp_a = 1.0f - ek_powf(2.71828183f, -6.28318531f * c->value / (f32)m->rate);
      }
      break;
    case EK_MIX_BUS_EFFECT:
      if (!b || !b->alive) break;
      b->effect = c->effect.fn;
      b->user = c->effect.user;
      b->game_cb = c->effect.game_cb;
      break;
    case EK_MIX_BUS_REMOVE:
      if (!b || c->slot == 0 || !b->alive) break;
      b->alive = false;
      for (u32 i = 0; i < EK_MIXER_VOICES; i++) {
        if (m->voices[i].handle && m->voices[i].bus == c->slot) m->voices[i].bus = 0;
      }
      for (u32 i = 1; i < EK_MIXER_BUSES; i++) {
        if (m->buses[i].alive && m->buses[i].parent == c->slot) m->buses[i].parent = 0;
      }
      ek_mix_bus_order(m);
      break;
    case EK_MIX_STREAM:
      if (c->slot >= EK_MIXER_STREAMS) break;
      m->streams[c->slot].data = c->stream.data;
      m->streams[c->slot].capacity = c->stream.capacity;
      m->streams[c->slot].channels = c->stream.channels;
      m->streams[c->slot].rate = c->stream.rate;
      break;
    case EK_MIX_RELEASE:
      for (u32 i = 0; i < EK_MIXER_VOICES; i++) {
        ek_mix_voice_t *w = &m->voices[i];
        if (!w->handle) continue;
        bool uses = c->source == EK_MIX_SOURCE_SOUND ? (const void *)w->sound == c->release
                                                     : (w->stream && (const void *)w->stream->data == c->release);
        if (uses) ek_mix_end(m, i);
      }
      if (c->source == EK_MIX_SOURCE_STREAM) {
        for (u32 i = 0; i < EK_MIXER_STREAMS; i++) {
          if ((const void *)m->streams[i].data == c->release) m->streams[i].data = NULL;
        }
      }
      break;
    case EK_MIX_DETACH_GAME_CBS:
      for (u32 i = 0; i < EK_MIXER_VOICES; i++) {
        ek_mix_voice_t *w = &m->voices[i];
        if (w->handle && w->source == EK_MIX_SOURCE_FN && w->game_cb) {
          w->fn = NULL;
          w->user = NULL;
          w->game_cb = false;
          ek_mix_end(m, i);
        }
      }
      for (u32 i = 0; i < EK_MIXER_BUSES; i++) {
        if (m->buses[i].game_cb) {
          m->buses[i].effect = NULL;
          m->buses[i].user = NULL;
          m->buses[i].game_cb = false;
        }
      }
      break;
    case EK_MIX_NOP:
      break;
  }
}

// ---------------------------------------------------------------------------
// Rendering

static void ek_mix_block(ek_mixer_t *m, f32 *out, u32 count) {
  EK_MEM_ZERO(m->buses[0].buf, (u64)count * 2 * sizeof(f32));
  for (u32 i = 0; i < m->bus_order_count; i++) EK_MEM_ZERO(m->buses[m->bus_order[i]].buf, (u64)count * 2 * sizeof(f32));
  for (u32 slot = 0; slot < EK_MIXER_VOICES; slot++) {
    if (m->voices[slot].handle) ek_mix_voice(m, slot, count);
  }
  for (u32 i = 0; i < m->bus_order_count; i++) {
    ek_mix_bus_t *b = &m->buses[m->bus_order[i]];
    ek_mix_bus_run(m, b, count);
    f32 *dst = m->buses[b->parent < EK_MIXER_BUSES && m->buses[b->parent].alive ? b->parent : 0].buf;
    for (u32 j = 0; j < count * 2; j++) dst[j] += b->buf[j];
  }
  ek_mix_bus_t *master = &m->buses[0];
  ek_mix_bus_run(m, master, count);
  f32 pl = m->peak_acc[0], pr = m->peak_acc[1];
  for (u32 j = 0; j < count; j++) {
    f32 l = EK_CLAMP(master->buf[j * 2], -1.0f, 1.0f);
    f32 r = EK_CLAMP(master->buf[j * 2 + 1], -1.0f, 1.0f);
    out[j * 2] = l;
    out[j * 2 + 1] = r;
    pl = EK_MAX(pl, ek_absf(l));
    pr = EK_MAX(pr, ek_absf(r));
  }
  m->peak_acc[0] = pl;
  m->peak_acc[1] = pr;
  m->now += count;
}

void ek_mixer_render(ek_mixer_t *m, f32 *out, u32 count) {
  u32 head = sp_atomic_u32_load(&m->head, SP_ATOMIC_ACQUIRE);
  u32 tail = sp_atomic_u32_load(&m->tail, SP_ATOMIC_RELAXED);
  for (; tail != head; tail++) ek_mix_apply(m, &m->ring[tail & (EK_MIXER_COMMANDS - 1u)]);
  sp_atomic_u32_store(&m->tail, tail, SP_ATOMIC_RELEASE);

  m->peak_acc[0] = m->peak_acc[1] = 0.0f;
  while (count) {
    u32 n = EK_MIN(count, EK_MIXER_BLOCK);
    ek_mix_block(m, out, n);
    out += (u64)n * 2;
    count -= n;
  }
  for (u32 slot = 0; slot < EK_MIXER_VOICES; slot++) {
    if (m->voices[slot].handle) sp_atomic_u64_store(&m->frames[slot], (u64)m->voices[slot].cursor, SP_ATOMIC_RELAXED);
  }
  for (u32 c = 0; c < 2; c++) {
    u32 bits;
    EK_MEM_COPY(&bits, &m->peak_acc[c], sizeof(bits));
    sp_atomic_u32_store(&m->peak[c], bits, SP_ATOMIC_RELAXED);
  }
  sp_atomic_u64_store(&m->clock, m->now, SP_ATOMIC_RELEASE);
}
