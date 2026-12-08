// A voice recorder that floats over the desktop: a rounded panel on a
// transparent, undecorated window that stays on top. Drag the panel to move
// it; everywhere around it, clicks go through to the windows underneath.
//
// Record from a microphone (the system's default, or one picked from the
// list under the editor), listen, choose the part to keep in the editor (drag
// its handles, or drag across the waveform; a click moves where playing
// starts), crop to it, and save it as WAV, MP3 or QOA in the Music folder's
// Recordings. A microphone that sends only silence (muted) is said so.
//
//   R record / stop    Space play / stop    E the editor    C crop    Ctrl+Z undo the crop
//   Ctrl+S save        Ctrl+Q quit
#include "ek.h"

#define RATE 48000u
#define BLOCK 480u                       // frames per waveform block: 10 ms
#define MAX_FRAMES (RATE * 60u * 20u)    // 20 minutes of mono (230 MB, committed as it records): saving converts it
                                         // to 16 bits in a lane's scratch arena (256 MB) beside the encoder's own
#define MAX_BLOCKS (MAX_FRAMES / BLOCK)
#define READ_CHUNK 4096u
#define MIN_SELECTION (RATE / 20u)       // 50 ms
#define MAX_MICS 16u
#define SILENT 0.00001f                  // -100 dB: a muted source sends zeros

// The window and the panel, logical pixels. The window is the panel and room
// for its shadow and the editor; the part the panel doesn't cover lets the
// mouse through.
#define WIN_W 460.0f
#define WIN_H 316.0f
#define MARGIN 14.0f
#define PANEL_W (WIN_W - 2.0f * MARGIN)
#define BAR_H 64.0f
#define EDITOR_H 210.0f
#define RADIUS 20.0f
#define WAVE_INSET 12.0f                 // the editor's waveform starts this far in, so the handles can be grabbed
#define GRAB 12.0f                       // a handle takes the mouse this close

#define RED EK_COLOR(242, 72, 72, 255)

typedef enum { FORMAT_WAV = 0, FORMAT_MP3, FORMAT_QOA } format_t;
static const char *const format_names[] = { "WAV", "MP3", "QOA" };
static const char *const format_exts[] = { "wav", "mp3", "qoa" };

// What is kept between runs (a save named "settings"): the microphone picked and the format.
typedef struct {
  u32 version; // SETTINGS_VERSION
  u32 format;
  c8 mic_id[128];
} settings_t;
#define SETTINGS_VERSION 1u

// A take playing: the audio thread reads the samples from `from` to `to`.
typedef struct {
  const f32 *samples;
  u64 from, to;
  sp_atomic_u32_t pos;  // frames played from `from`
  sp_atomic_u32_t stop; // lane 0 let go of it: play silence
  sp_atomic_u32_t done; // reached `to`
} player_t;

typedef enum { GRAB_NONE = 0, GRAB_START, GRAB_END, GRAB_NEW } grab_t;
#define MICS_POPUP "mics"


typedef struct {
  // The take: mono floats, and the loudest sample of every block.
  ek_arena_t *take_arena, *peak_arena;
  f32 *samples;
  u64 frames;
  f32 *peaks;
  u32 blocks;
  f32 block_peak;
  u32 block_fill;
  bool recording;
  bool unsaved;
  bool no_mic;  // the null input: there is no microphone
  f32 level;    // the microphone's, falling slowly
  f32 heard;    // the take's loudest sample so far
  bool silent_warned;
  // The microphone: the one picked (id empty: the system's default) and the list last read.
  ek_mic_device_t mics[MAX_MICS];
  u32 mic_count;
  c8 mic_id[128];
  c8 mic_name[128];
  // What the editor shows (the crop), the selection in it, and where playing starts (frames).
  u64 view_a, view_b, sel_a, sel_b, cursor;
  grab_t grab;
  grab_t hover;      // the handle under the mouse
  u64 anchor;
  f32 press_x;
  // Playing.
  player_t players[2]; // the one stopped last may still be fading out
  u32 player;
  ek_voice_t voice;
  bool playing;
  // The panel.
  bool expanded;
  f32 open;          // the editor's opening, 0..1
  u32 format;
  bool quit_armed;   // the close button was pressed once with an unsaved take
  c8 status[256];
  u32 status_len;
  ek_ui_tone_t status_tone;
  ek_font_t mono;
  ek_request_t settings; // reading them at start
  f32 read[READ_CHUNK];
} app_t;

// ---------------------------------------------------------------------------
// Small helpers

static sp_str_t fmt_time(c8 *buf, u32 cap, u64 frames) {
  u64 tenths = frames * 10u / RATE;
  return sp_fmt_buf(buf, cap, "{}:{:0>2}.{}", sp_fmt_uint(tenths / 600u), sp_fmt_uint(tenths / 10u % 60u),
                    sp_fmt_uint(tenths % 10u)).value;
}

static void set_status(app_t *s, ek_ui_tone_t tone, sp_str_t text) {
  s->status_len = EK_MIN(text.len, (u32)sizeof(s->status));
  EK_MEM_COPY(s->status, text.data, s->status_len);
  s->status_tone = tone;
}

// 0..1 for a peak: -45 dB to 0 dB, bent so a room's hiss (-25 dB on a laptop) stays low beside a voice.
static f32 bar_level(f32 peak) {
  if (peak <= 0.0f) return 0.0f;
  f32 db = 20.0f * 0.30103f * ek_log2f(peak);
  f32 t = EK_CLAMP((db + 45.0f) / 45.0f, 0.0f, 1.0f);
  return t * ek_sqrtf(t);
}

// The loudest sample from `from` to `to`, by blocks.
static f32 peak_of(const app_t *s, u64 from, u64 to) {
  if (to <= from || !s->blocks) return 0.0f;
  u64 b0 = from / BLOCK, b1 = EK_MIN((to - 1u) / BLOCK + 1u, (u64)s->blocks);
  f32 m = 0.0f;
  for (u64 b = b0; b < b1; b++) m = EK_MAX(m, s->peaks[b]);
  return m;
}

static ek_color_t with_alpha(ek_color_t c, f32 a) {
  c.a = (u8)EK_CLAMP((f32)c.a * a, 0.0f, 255.0f);
  return c;
}

// ---------------------------------------------------------------------------
// Playing: a generator voice reads the take where it is

static void player_fn(void *user, f32 *frames, u32 count, u32 rate) {
  (void)rate; // the take is at the mixer's rate
  player_t *p = user;
  u32 pos = sp_atomic_u32_load(&p->pos, SP_ATOMIC_RELAXED);
  u64 left = sp_atomic_u32_load(&p->stop, SP_ATOMIC_ACQUIRE) ? 0u : p->to - p->from - pos;
  u32 n = (u32)EK_MIN((u64)count, left);
  const f32 *src = p->samples + p->from + pos;
  for (u32 i = 0; i < n; i++) frames[i * 2u] = frames[i * 2u + 1u] = src[i];
  EK_MEM_ZERO(frames + (u64)n * 2u, (u64)(count - n) * 2u * sizeof(f32));
  sp_atomic_u32_store(&p->pos, pos + n, SP_ATOMIC_RELEASE);
  if (n < count) sp_atomic_u32_store(&p->done, 1, SP_ATOMIC_RELEASE);
}

static void play_stop(ek_t *e, app_t *s) {
  if (!s->playing) return;
  sp_atomic_u32_store(&s->players[s->player].stop, 1, SP_ATOMIC_RELEASE);
  ek_voice_stop(e, s->voice);
  s->voice = (ek_voice_t){0};
  s->playing = false;
}

// The selection, from the cursor when it is inside it.
static void play_start(ek_t *e, app_t *s) {
  play_stop(e, s);
  if (s->recording || s->sel_b <= s->sel_a) return;
  u64 from = s->cursor > s->sel_a && s->cursor + RATE / 100u < s->sel_b ? s->cursor : s->sel_a;
  s->player ^= 1u;
  player_t *p = &s->players[s->player];
  p->samples = s->samples;
  p->from = from;
  p->to = s->sel_b;
  sp_atomic_u32_store(&p->pos, 0, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&p->stop, 0, SP_ATOMIC_RELEASE);
  sp_atomic_u32_store(&p->done, 0, SP_ATOMIC_RELEASE);
  s->voice = ek_audio_play_fn(e, player_fn, p, &(ek_play_t){ .priority = 10 });
  s->playing = s->voice.v != 0;
}

static u64 playhead(const app_t *s) {
  const player_t *p = &s->players[s->player];
  return p->from + sp_atomic_u32_load((sp_atomic_u32_t *)&p->pos, SP_ATOMIC_ACQUIRE);
}

// ---------------------------------------------------------------------------
// Recording

static void take_append(app_t *s, const f32 *in, u32 n) {
  n = (u32)EK_MIN((u64)n, MAX_FRAMES - s->frames);
  if (!n) return;
  f32 *dst = EK_PUSH_ARRAY_NO_ZERO(s->take_arena, f32, n); // written in full below
  if (!dst) return;
  if (!s->samples) s->samples = dst;
  EK_ASSERT(dst == s->samples + s->frames); // one reservation: the take is contiguous
  EK_MEM_COPY(dst, in, (u64)n * sizeof(f32));
  for (u32 i = 0; i < n; i++) {
    f32 a = in[i] < 0.0f ? -in[i] : in[i];
    s->block_peak = EK_MAX(s->block_peak, a);
    s->heard = EK_MAX(s->heard, a);
    if (++s->block_fill == BLOCK) {
      f32 *slot = EK_PUSH(s->peak_arena, f32);
      if (!s->peaks) s->peaks = slot;
      *slot = s->block_peak;
      s->blocks++;
      s->block_peak = 0.0f;
      s->block_fill = 0;
    }
  }
  s->frames += n;
}

// Everything the microphone heard since the last frame.
static void record_drain(ek_t *e, app_t *s) {
  for (u32 n; (n = ek_mic_read(e, s->read, READ_CHUNK)) > 0;) take_append(s, s->read, n);
}

// The microphones there are now; the shown name follows the default unless one was picked (and is still there).
static void mics_refresh(ek_t *e, app_t *s) {
  u32 listed = ek_mic_devices(e, s->mics, MAX_MICS);
  // Bluetooth headsets can show one source twice (another node while recording from it): one line a name, the
  // default's if it is one of them.
  s->mic_count = 0;
  for (u32 i = 0; i < listed; i++) {
    u32 same = s->mic_count;
    for (u32 j = 0; j < s->mic_count; j++) {
      if (sp_cstr_equal(s->mics[j].name, s->mics[i].name)) same = j;
    }
    if (same == s->mic_count) s->mics[s->mic_count++] = s->mics[i];
    else if (s->mics[i].is_default) s->mics[same] = s->mics[i];
  }
  for (u32 i = 0; i < s->mic_count; i++) {
    EK_LOG(EK_LOG_DEBUG, "recorder", "microphone {}: {}{}", sp_fmt_cstr(s->mics[i].id), sp_fmt_cstr(s->mics[i].name),
           sp_fmt_cstr(s->mics[i].is_default ? " (default)" : ""));
  }
  bool found = false;
  for (u32 i = 0; i < s->mic_count && s->mic_id[0]; i++) found |= sp_cstr_equal(s->mics[i].id, s->mic_id);
  if (!found) s->mic_id[0] = 0;
  if (!s->mic_id[0]) {
    sp_str_t name = sp_str_lit("Default microphone");
    for (u32 i = 0; i < s->mic_count; i++) {
      if (s->mics[i].is_default) name = sp_cstr_as_str(s->mics[i].name);
    }
    u32 n = EK_MIN(name.len, (u32)sizeof(s->mic_name) - 1u);
    EK_MEM_COPY(s->mic_name, name.data, n);
    s->mic_name[n] = 0;
  }
}

static void settings_write(ek_t *e, const app_t *s) {
  settings_t st = { .version = SETTINGS_VERSION, .format = s->format };
  EK_MEM_COPY(st.mic_id, s->mic_id, sizeof(st.mic_id));
  ek_request_free(e, ek_save_write(e, "settings", &st, sizeof(st))); // the write lands on its own
}

// The settings, once their read is done.
static void settings_apply(ek_t *e, app_t *s) {
  if (!s->settings.v || ek_request_status(e, s->settings) == EK_REQUEST_PENDING) return;
  ek_temp_t t = ek_scratch_begin(NULL);
  sp_mem_slice_t bytes = {0};
  if (ek_request_take(e, s->settings, t.arena, &bytes) == EK_OK && bytes.len == sizeof(settings_t)) {
    settings_t st;
    EK_MEM_COPY(&st, bytes.data, sizeof(st));
    st.mic_id[sizeof(st.mic_id) - 1u] = 0;
    if (st.version == SETTINGS_VERSION) {
      s->format = EK_MIN(st.format, (u32)FORMAT_QOA);
      for (u32 i = 0; i < s->mic_count && st.mic_id[0]; i++) {
        if (sp_cstr_equal(s->mics[i].id, st.mic_id)) {
          EK_MEM_COPY(s->mic_id, s->mics[i].id, sizeof(s->mic_id));
          EK_MEM_COPY(s->mic_name, s->mics[i].name, sizeof(s->mic_name));
        }
      }
    }
  }
  ek_temp_end(t);
  ek_request_free(e, s->settings);
  s->settings = (ek_request_t){0};
}

static void mic_pick(app_t *s, const ek_mic_device_t *m) {
  EK_MEM_COPY(s->mic_id, m->id, sizeof(s->mic_id));
  EK_MEM_COPY(s->mic_name, m->name, sizeof(s->mic_name));
  s->mic_id[sizeof(s->mic_id) - 1u] = s->mic_name[sizeof(s->mic_name) - 1u] = 0;
}

static void record_start(ek_t *e, app_t *s) {
  play_stop(e, s);
  // The players may still be told to stop: nothing of theirs reads the take after their stop flag.
  ek_arena_clear(s->take_arena);
  ek_arena_clear(s->peak_arena);
  s->samples = NULL;
  s->peaks = NULL;
  s->frames = 0;
  s->blocks = 0;
  s->block_peak = 0.0f;
  s->block_fill = 0;
  s->view_a = s->view_b = s->sel_a = s->sel_b = s->cursor = 0;
  s->heard = 0.0f;
  s->silent_warned = false;
  if (!ek_mic_start_pro(e, &(ek_mic_desc_t){ .channels = 1, .device = s->mic_id[0] ? s->mic_id : NULL })) {
    set_status(s, EK_UI_TONE_BAD, sp_str_lit("The microphone didn't open"));
    return;
  }
  ek_mic_info_t mic = ek_mic_info(e);
  s->no_mic = sp_cstr_equal(mic.backend, "null");
  s->recording = true;
  s->unsaved = true;
  s->quit_armed = false;
  c8 buf[192];
  set_status(s, s->no_mic ? EK_UI_TONE_WARN : EK_UI_TONE_NEUTRAL,
             s->no_mic ? sp_str_lit("No microphone: recording silence")
                       : sp_fmt_buf(buf, sizeof(buf), "Recording from {}", sp_fmt_cstr(s->mic_name)).value);
}

static void record_stop(ek_t *e, app_t *s) {
  if (!s->recording) return;
  ek_mic_stop(e);
  record_drain(e, s); // what was heard before it stopped
  s->recording = false;
  s->view_a = s->sel_a = s->cursor = 0;
  s->view_b = s->sel_b = s->frames;
  ek_mic_info_t mic = ek_mic_info(e);
  c8 t[32], buf[96];
  sp_str_t text = sp_fmt_buf(buf, sizeof(buf), "Recorded {}{}", sp_fmt_str(fmt_time(t, sizeof(t), s->frames)),
                             sp_fmt_cstr(mic.dropped ? " (some was lost)" : "")).value;
  if (!s->silent_warned) set_status(s, EK_UI_TONE_NEUTRAL, text);
  if (s->frames) s->expanded = true;
}

// ---------------------------------------------------------------------------
// Editing and saving

static void crop(ek_t *e, app_t *s) {
  if (s->recording || s->sel_b <= s->sel_a || (s->sel_a == s->view_a && s->sel_b == s->view_b)) return;
  play_stop(e, s);
  s->view_a = s->cursor = s->sel_a;
  s->view_b = s->sel_b;
  set_status(s, EK_UI_TONE_NEUTRAL, sp_str_lit("Cropped: the undo button gives the rest back"));
}

static void uncrop(ek_t *e, app_t *s) {
  if (s->recording || (s->view_a == 0 && s->view_b == s->frames)) return;
  play_stop(e, s);
  s->sel_a = s->view_a;
  s->sel_b = s->view_b;
  s->view_a = 0;
  s->view_b = s->frames;
  set_status(s, EK_UI_TONE_NEUTRAL, sp_str_lit("The whole take again"));
}

// The crop (what the editor shows) into Music/Recordings, named by the time.
static void save(ek_t *e, app_t *s) {
  if (s->recording || s->view_b <= s->view_a) return;
  u64 count = s->view_b - s->view_a;
  ek_arena_t *arena = ek_arena_create(count * sizeof(f32) + EK_MB(32));
  if (!arena) return;
  ek_audio_encode_t how = { .format = s->format == FORMAT_MP3 ? EK_AUDIO_FORMAT_MP3
                                    : s->format == FORMAT_QOA ? EK_AUDIO_FORMAT_QOA
                                                              : EK_AUDIO_FORMAT_WAV,
                            .kbps = 128 };
  sp_mem_slice_t file = ek_audio_encode(e, arena, s->samples + s->view_a, count, 1, RATE, &how);
  sp_str_t dir = {0}, home = {0};
  ek_fs_known_dir(e, arena, EK_DIR_HOME, &home);
  if (ek_fs_known_dir(e, arena, EK_DIR_MUSIC, &dir) == EK_OK) dir = ek_path_join(arena, dir, sp_str_lit("Recordings"));
  c8 dir_c[1024];
  sp_str_r d = sp_fmt_buf(dir_c, sizeof(dir_c) - 1, "{}", sp_fmt_str(dir));
  dir_c[d.err ? 0 : d.value.len] = 0;
  if (!dir.len || ek_fs_make_dir(e, dir_c) != EK_OK) {
    dir = sp_str_lit("."); // the working directory
    dir_c[0] = '.', dir_c[1] = 0;
  }
  // recording-2026-12-06-153012.wav; another save in the same second gets -2, -3...
  ek_date_t now = ek_date_now(e);
  c8 stem[1100], path[1200];
  sp_str_r st = sp_fmt_buf(stem, sizeof(stem), "{}/recording-{}-{:0>2}-{:0>2}-{:0>2}{:0>2}{:0>2}", sp_fmt_cstr(dir_c),
                           sp_fmt_int(now.year), sp_fmt_uint(now.month), sp_fmt_uint(now.day), sp_fmt_uint(now.hour),
                           sp_fmt_uint(now.minute), sp_fmt_uint(now.second));
  sp_str_r p = { .err = st.err };
  for (u32 n = 1; n < 100u && !st.err; n++) {
    c8 suffix[8] = { 0 };
    if (n > 1u) sp_fmt_buf(suffix, sizeof(suffix) - 1, "-{}", sp_fmt_uint(n));
    p = sp_fmt_buf(path, sizeof(path) - 1, "{}{}.{}", sp_fmt_str(st.value), sp_fmt_cstr(suffix),
                   sp_fmt_cstr(format_exts[s->format]));
    path[p.err ? 0 : p.value.len] = 0;
    ek_file_info_t info;
    if (p.err || ek_fs_info(e, path, &info) == EK_ERR_NOT_FOUND) break;
  }
  if (p.err) path[0] = 0;
  ek_err_t err = file.len ? ek_fs_write(e, path, file.data, file.len) : EK_ERR_OUT_OF_MEMORY;
  c8 buf[256];
  if (err == EK_OK) {
    sp_str_t shown = p.value;
    if (home.len && shown.len > home.len && EK_MEM_EQ(shown.data, home.data, home.len)) { // ~ for the home
      sp_str_t rest = { .data = shown.data + home.len, .len = shown.len - home.len };
      shown = sp_fmt_buf(buf + 128, 128, "~{}", sp_fmt_str(rest)).value;
    }
    set_status(s, EK_UI_TONE_GOOD, sp_fmt_buf(buf, 128, "Saved {}", sp_fmt_str(shown)).value);
    s->unsaved = false;
    EK_LOG(EK_LOG_INFO, "recorder", "saved {} ({} bytes)", sp_fmt_cstr(path), sp_fmt_uint(file.len));
  } else {
    set_status(s, EK_UI_TONE_BAD, sp_fmt_buf(buf, sizeof(buf), "Couldn't save: {}", sp_fmt_cstr(ek_err_name(err))).value);
  }
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// Drawing (UI draw callbacks: after the frame, window pixels)

// Rounded bars from the centre line, one per `pitch` pixels.
static void draw_bar(ek_t *e, f32 x, f32 cy, f32 w, f32 h, ek_color_t color) {
  ek_draw_rect_pro(e, (ek_rect_t){ x, cy - h * 0.5f, w, h }, &(ek_shape_style_t){ .color = color, .radius = w * 0.5f });
}

// The bar's waveform: the last 2.4 s while recording, the take (or the playing part) otherwise.
static void draw_live(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const app_t *s = user;
  ek_rect_t r = it->rect;
  f32 sc = it->scale, pitch = 4.0f * sc, w = 2.0f * sc, cy = r.y + r.height * 0.5f;
  u32 n = (u32)(r.width / pitch);
  if (!n) return;
  f32 x0 = r.x + (r.width - (f32)n * pitch) * 0.5f;
  if (s->recording) {
    const u64 span = BLOCK * 6u; // 60 ms a bar, the newest at the right
    u64 end = s->frames;
    for (u32 i = 0; i < n; i++) {
      u64 back = (u64)(n - i) * span;
      f32 lv = end >= back ? bar_level(peak_of(s, end - back, end - back + span)) : 0.0f;
      draw_bar(e, x0 + (f32)i * pitch, cy, w, EK_MAX(lv * r.height, w), with_alpha(RED, 0.45f + 0.55f * lv));
    }
    return;
  }
  u64 a = s->view_a, b = s->view_b;
  u64 head = s->playing ? playhead(s) : 0;
  for (u32 i = 0; i < n; i++) {
    u64 f0 = a + (b - a) * i / n, f1 = a + (b - a) * (i + 1u) / n;
    f32 lv = b > a ? bar_level(peak_of(s, f0, f1)) : 0.0f;
    bool heard = s->playing && f0 < head;
    ek_color_t c = heard ? EK_COLOR(255, 255, 255, 235) : EK_COLOR(255, 255, 255, 110);
    draw_bar(e, x0 + (f32)i * pitch, cy, w, EK_MAX(lv * r.height, w), c);
  }
}

static f32 frame_x(const app_t *s, ek_rect_t r, f32 sc, u64 frame) {
  f32 inset = WAVE_INSET * sc, w = r.width - 2.0f * inset;
  u64 len = s->view_b > s->view_a ? s->view_b - s->view_a : 1u;
  f32 t = frame <= s->view_a ? 0.0f : (f32)((f64)(frame - s->view_a) / (f64)len);
  return r.x + inset + EK_MIN(t, 1.0f) * w;
}

// The editor: the take (or the crop) as bars; what the handles leave out is dimmed, what they keep is bright.
static void draw_editor(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const app_t *s = user;
  ek_rect_t r = it->rect;
  f32 sc = it->scale, pitch = 3.0f * sc, w = 2.0f * sc, cy = r.y + r.height * 0.5f;
  f32 inset = WAVE_INSET * sc, span = r.width - 2.0f * inset, h = r.height - 22.0f * sc;
  ek_color_t accent = it->theme->accent;
  if (s->view_b <= s->view_a) {
    ek_draw_line(e, (ek_vec2_t){ r.x + inset, cy }, (ek_vec2_t){ r.x + r.width - inset, cy }, sc,
                 EK_COLOR(255, 255, 255, 40));
    return;
  }
  f32 xa = frame_x(s, r, sc, s->sel_a), xb = frame_x(s, r, sc, s->sel_b);
  f32 top = r.y + 4.0f * sc, height = r.height - 8.0f * sc;
  ek_draw_rect_pro(e, (ek_rect_t){ xa, top, xb - xa, height },
                   &(ek_shape_style_t){ .color = with_alpha(accent, 0.13f), .radius = 4.0f * sc });
  u32 n = (u32)(span / pitch);
  u64 len = s->view_b - s->view_a;
  u64 head = s->playing ? playhead(s) : 0;
  for (u32 i = 0; i < n; i++) {
    u64 f0 = s->view_a + len * i / n, f1 = s->view_a + len * (i + 1u) / n;
    f32 lv = bar_level(peak_of(s, f0, f1));
    bool kept = f1 > s->sel_a && f0 < s->sel_b, heard = s->playing && f0 < head && f0 >= s->sel_a;
    ek_color_t c = heard ? accent : kept ? EK_COLOR(255, 255, 255, 230) : EK_COLOR(255, 255, 255, 55);
    draw_bar(e, r.x + inset + (f32)i * pitch, cy, w, EK_MAX(lv * h, w), c);
  }
  // Where playing starts (dashed), or where it is (solid).
  if (s->playing) {
    f32 x = frame_x(s, r, sc, head);
    ek_draw_line(e, (ek_vec2_t){ x, top }, (ek_vec2_t){ x, top + height }, 1.5f * sc, EK_WHITE);
  } else if (s->cursor > s->sel_a && s->cursor < s->sel_b) {
    f32 x = frame_x(s, r, sc, s->cursor);
    ek_draw_line_pro(e, (ek_vec2_t){ x, top }, (ek_vec2_t){ x, top + height }, 1.5f * sc,
                     &(ek_shape_style_t){ .color = EK_COLOR(255, 255, 255, 170), .dash = 3.0f * sc, .cap = EK_CAP_BUTT });
  }
  // The handles: a line the height of the box with a grip in its middle, wider when the mouse is on it.
  for (u32 k = 0; k < 2u; k++) {
    grab_t which = k ? GRAB_END : GRAB_START;
    f32 x = k ? xb : xa;
    bool held = s->grab == which, hot = held || s->hover == which;
    ek_color_t c = held ? EK_WHITE : accent;
    ek_draw_line(e, (ek_vec2_t){ x, top }, (ek_vec2_t){ x, top + height }, (hot ? 3.0f : 2.0f) * sc, c);
    f32 gw = (hot ? 10.0f : 8.0f) * sc, gh = 28.0f * sc;
    ek_draw_rect_pro(e, (ek_rect_t){ x - gw * 0.5f, cy - gh * 0.5f, gw, gh },
                     &(ek_shape_style_t){ .color = c, .radius = gw * 0.5f });
    for (u32 g = 0; g < 3u; g++) { // grip lines
      f32 gy = cy + ((f32)g - 1.0f) * 5.0f * sc;
      ek_draw_line(e, (ek_vec2_t){ x - 2.0f * sc, gy }, (ek_vec2_t){ x + 2.0f * sc, gy }, sc, EK_COLOR(0, 0, 0, 120));
    }
  }
}

// A microphone: a capsule in a cup on a stand.
static void draw_mic(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  (void)user;
  ek_rect_t r = it->rect;
  f32 sc = it->scale, cx = r.x + r.width * 0.5f;
  ek_color_t c = it->theme->text_weak;
  ek_draw_rect_pro(e, (ek_rect_t){ cx - 2.5f * sc, r.y + 1.0f * sc, 5.0f * sc, 8.0f * sc },
                   &(ek_shape_style_t){ .color = c, .radius = 2.5f * sc });
  ek_vec2_t cup = { cx, r.y + 6.0f * sc };
  ek_draw_ring(e, cup, 3.6f * sc, 4.8f * sc, 0.0f, 180.0f, c);
  ek_draw_line(e, (ek_vec2_t){ cx, cup.y + 4.8f * sc }, (ek_vec2_t){ cx, r.y + r.height - 1.0f * sc }, 1.2f * sc, c);
}

// The record button: a dot, or a square while recording, in a ring that breathes with the level.
static void draw_record(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  const app_t *s = user;
  ek_rect_t r = it->rect;
  ek_vec2_t c = { r.x + r.width * 0.5f, r.y + r.height * 0.5f };
  f32 rad = r.width * 0.5f;
  if (s->recording) {
    f32 ring = rad * (0.78f + 0.2f * bar_level(s->level));
    ek_draw_ring(e, c, ring - 2.0f * it->scale, ring, 0.0f, 360.0f, with_alpha(RED, 0.55f));
    f32 side = rad * 0.62f;
    ek_draw_rect_pro(e, (ek_rect_t){ c.x - side * 0.5f, c.y - side * 0.5f, side, side },
                     &(ek_shape_style_t){ .color = RED, .radius = 3.0f * it->scale });
  } else {
    ek_draw_circle(e, c, rad * 0.42f, RED);
  }
}

// ---------------------------------------------------------------------------
// The panel

static ek_ui_signal_t round_button(ek_ui_t *ui, const char *key, f32 size, ek_ui_icon_t icon, ek_ui_draw_fn *draw,
                                   void *user, f32 icon_t) {
  ek_ui_box_t *b = ek_ui_box_begin(ui, sp_cstr_as_str(key), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .radius = size * 0.5f,
    .background = EK_COLOR(255, 255, 255, 14), .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS, .kind = EK_UI_KIND_BUTTON,
    .cursor = EK_CURSOR_HAND, .draw = draw, .user = user });
  ek_ui_signal_t sg = ek_ui_signal(ui, b);
  if (icon != EK_UI_ICON_NONE) {
    f32 is = size * 0.46f;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is),
                                                            .icon = icon, .icon_t = icon_t, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
  return sg;
}

static void bar(ek_t *e, app_t *s, ek_ui_t *ui) {
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  EK_UI_BOX(ui, "bar", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .height = EK_UI_FIXED(BAR_H),
            .padding = EK_UI_PAD_XY(12, 0), .gap = 10, .align_y = EK_UI_ALIGN_CENTER) {
    ek_ui_signal_t rec = round_button(ui, "record", 42, EK_UI_ICON_NONE, draw_record, s, 0);
    if (rec.clicked) {
      if (s->recording) record_stop(e, s);
      else record_start(e, s);
    }
    EK_UI_BOX(ui, "clock", .direction = EK_UI_COLUMN, .width = EK_UI_FIXED(76), .gap = 1) {
      c8 t[32];
      u64 shown = s->recording ? s->frames : s->playing ? playhead(s) - s->view_a : s->view_b - s->view_a;
      ek_ui_text_box(ui, (sp_str_t){0}, fmt_time(t, sizeof(t), shown),
                     &(ek_ui_text_style_t){ .font = s->mono, .size = 19, .color = s->recording ? RED : th->text },
                     &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
      bool silent = s->recording && s->silent_warned;
      const char *what = s->recording ? (s->no_mic ? "no microphone" : silent ? "hearing nothing" : "recording")
                       : s->playing   ? "playing"
                       : s->frames    ? (s->unsaved ? "not saved" : "saved")
                                      : "ready";
      ek_ui_label_pro(ui, sp_cstr_as_str(what), &(ek_ui_label_t){ .scale = 0.82f, .weak = !silent, .no_wrap = true,
                                                                  .tone = silent ? EK_UI_TONE_WARN : EK_UI_TONE_NEUTRAL });
    }
    EK_UI_BOX(ui, "live", .width = EK_UI_GROW(), .height = EK_UI_FIXED(34), .draw = draw_live, .user = s) {}
    EK_UI_DISABLED_IF(ui, s->recording || !s->frames) {
      ek_ui_signal_t play = round_button(ui, "play", 34, s->playing ? EK_UI_ICON_STOP : EK_UI_ICON_PLAY, NULL, NULL, 1);
      if (play.clicked) {
        if (s->playing) play_stop(e, s);
        else play_start(e, s);
      }
    }
    ek_ui_signal_t more = round_button(ui, "editor", 30, EK_UI_ICON_CHEVRON, NULL, NULL, s->open);
    if (more.clicked) s->expanded = !s->expanded;
    ek_ui_signal_t close = round_button(ui, "close", 26, EK_UI_ICON_CLOSE, NULL, NULL, 1);
    if (close.clicked) {
      if (s->unsaved && s->frames && !s->quit_armed) {
        s->quit_armed = true;
        s->expanded = true;
        set_status(s, EK_UI_TONE_WARN, sp_str_lit("The take isn't saved: close again to drop it"));
      } else {
        ek_quit(e);
      }
    }
  }
}

// The waveform's mouse: drag a handle, drag across to choose anew, click to move where playing starts, double-click
// for all of it.
static void wave_input(ek_t *e, app_t *s, ek_ui_t *ui, ek_ui_box_t *box) {
  ek_ui_signal_t sg = ek_ui_signal(ui, box);
  ek_rect_t r = ek_ui_box_state(box).rect;
  f32 sc = ek_ui_scale(ui), inset = WAVE_INSET * sc, span = r.width - 2.0f * inset;
  s->hover = GRAB_NONE;
  if (span <= 1.0f || s->view_b <= s->view_a || s->recording) return;
  u64 len = s->view_b - s->view_a;
  f32 t = EK_CLAMP((sg.mouse.x - inset) / span, 0.0f, 1.0f);
  u64 at = s->view_a + (u64)((f64)t * (f64)len);
  ek_rect_t local = { 0, 0, r.width, r.height };
  f32 da = ek_absf(sg.mouse.x - frame_x(s, local, sc, s->sel_a));
  f32 db = ek_absf(sg.mouse.x - frame_x(s, local, sc, s->sel_b)), grab_px = GRAB * sc;
  grab_t near_handle = da < grab_px && da <= db ? GRAB_START : db < grab_px ? GRAB_END : GRAB_NONE;
  if (sg.hovered && s->grab == GRAB_NONE) s->hover = near_handle;
  bool on_handle = s->hover != GRAB_NONE || s->grab == GRAB_START || s->grab == GRAB_END;
  ek_ui_box_desc(box)->cursor = on_handle ? EK_CURSOR_RESIZE_EW : EK_CURSOR_ARROW;
  if (sg.pressed) {
    s->grab = near_handle != GRAB_NONE ? near_handle : GRAB_NEW;
    s->anchor = at;
    s->press_x = sg.mouse.x;
  }
  if (sg.down) {
    if (s->grab == GRAB_START) s->sel_a = EK_MIN(at, s->sel_b > MIN_SELECTION ? s->sel_b - MIN_SELECTION : 0u);
    if (s->grab == GRAB_END) s->sel_b = EK_MAX(at, s->sel_a + MIN_SELECTION);
    if (s->grab == GRAB_NEW && ek_absf(sg.mouse.x - s->press_x) > 4.0f * sc) {
      s->sel_a = EK_MIN(s->anchor, at);
      s->sel_b = EK_MAX(EK_MAX(s->anchor, at), s->sel_a + MIN_SELECTION);
    }
    s->sel_a = EK_MAX(s->sel_a, s->view_a);
    s->sel_b = EK_MIN(s->sel_b, s->view_b);
  }
  if (sg.released) {
    bool click = s->grab == GRAB_NEW && ek_absf(sg.mouse.x - s->press_x) <= 4.0f * sc;
    if (sg.double_clicked) { // all of it (a drag's end doesn't count as the first click)
      s->sel_a = s->cursor = s->view_a;
      s->sel_b = s->view_b;
      click = false;
    } else if (click) {
      s->cursor = EK_CLAMP(s->anchor, s->sel_a, s->sel_b); // where playing starts
    }
    s->cursor = EK_CLAMP(s->cursor, s->sel_a, s->sel_b);
    if (s->playing && (click || s->grab != GRAB_NONE)) play_start(e, s);
    s->grab = GRAB_NONE;
  }
}

// The microphone button and its list (a popup of our own, so the frame knows when it is open: the window must take
// the mouse there too).
static void mic_menu(ek_t *e, app_t *s, ek_ui_t *ui) {
  const ek_ui_theme_t *th = ek_ui_theme(ui);
  ek_ui_box_t *b = ek_ui_box_begin(ui, sp_str_lit("mic"), &(ek_ui_box_desc_t){
    .direction = EK_UI_ROW, .width = EK_UI_FIT(.max = 190), .height = EK_UI_FIXED(24), .padding = EK_UI_PAD_XY(8, 0),
    .gap = 6, .radius = 8, .background = EK_COLOR(255, 255, 255, 10), .align_y = EK_UI_ALIGN_CENTER,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS, .kind = EK_UI_KIND_BUTTON,
    .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t sg = ek_ui_signal(ui, b);
  EK_UI_BOX(ui, "##icon", .width = EK_UI_FIXED(12), .height = EK_UI_FIXED(15), .draw = draw_mic) {}
  ek_ui_label_pro(ui, sp_cstr_as_str(s->mic_name),
                  &(ek_ui_label_t){ .scale = 0.85f, .ellipsis = true, .width = EK_UI_FIT(.max = 150) });
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(8), .height = EK_UI_FIXED(8),
                                                          .icon = EK_UI_ICON_CHEVRON, .icon_t = 1.0f,
                                                          .icon_color = th->text_weak, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  if (sg.clicked && !s->recording) {
    mics_refresh(e, s);
    ek_ui_popup_open(ui, sp_str_lit(MICS_POPUP), &(ek_ui_popup_t){ .anchor = ek_ui_box_state(b).rect, .width = 260 });
  }
  if (ek_ui_popup_begin(ui, sp_str_lit(MICS_POPUP))) {
    ek_ui_label_pro(ui, sp_str_lit("Record from"), &(ek_ui_label_t){ .scale = 0.8f, .weak = true });
    c8 def[192];
    sp_str_t def_name = sp_str_lit("The system's default##default");
    for (u32 i = 0; i < s->mic_count; i++) {
      if (s->mics[i].is_default) {
        def_name = sp_fmt_buf(def, sizeof(def), "Default ({})##default", sp_fmt_cstr(s->mics[i].name)).value;
      }
    }
    if (ek_ui_selectable(ui, def_name, !s->mic_id[0]).clicked) {
      s->mic_id[0] = 0;
      mics_refresh(e, s);
      settings_write(e, s);
      ek_ui_popup_close(ui);
    }
    for (u32 i = 0; i < s->mic_count; i++) {
      c8 label[300];
      sp_str_t text = sp_fmt_buf(label, sizeof(label), "{}##{}", sp_fmt_cstr(s->mics[i].name),
                                 sp_fmt_cstr(s->mics[i].id)).value;
      if (ek_ui_selectable(ui, text, sp_cstr_equal(s->mic_id, s->mics[i].id)).clicked) {
        mic_pick(s, &s->mics[i]);
        settings_write(e, s);
        set_status(s, EK_UI_TONE_NEUTRAL, sp_str_lit("The next recording uses this microphone"));
        ek_ui_popup_close(ui);
      }
    }
    if (!s->mic_count) {
      ek_ui_label_pro(ui, sp_str_lit("This system can't list its microphones"),
                      &(ek_ui_label_t){ .scale = 0.85f, .weak = true });
    }
    ek_ui_popup_end(ui);
  }
}

static void editor(ek_t *e, app_t *s, ek_ui_t *ui) {
  EK_UI_BOX(ui, "editor", .direction = EK_UI_COLUMN, .width = EK_UI_GROW(), .height = EK_UI_FIXED(EDITOR_H),
            .padding = (ek_ui_pad_t){ 12, 12, 2, 12 }, .gap = 8) {
    ek_ui_box_t *wave = ek_ui_box_begin(ui, sp_str_lit("wave"), &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_FIXED(96), .radius = 12, .background = EK_COLOR(255, 255, 255, 9),
      .border = EK_COLOR(255, 255, 255, 14), .border_width = 1, .flags = EK_UI_CLICKABLE, .draw = draw_editor, .user = s });
    wave_input(e, s, ui, wave);
    ek_ui_box_end(ui);
    EK_UI_BOX(ui, "times", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .align_y = EK_UI_ALIGN_CENTER) {
      c8 a[32], b[32], l[32], mid[96];
      ek_ui_label_t weak = { .scale = 0.85f, .weak = true, .no_wrap = true };
      ek_ui_label_pro(ui, fmt_time(a, sizeof(a), s->sel_a - s->view_a), &weak);
      ek_ui_spacer(ui);
      sp_str_t length = fmt_time(l, sizeof(l), s->sel_b - s->sel_a);
      sp_str_t sel = s->view_b > s->view_a ? sp_fmt_buf(mid, sizeof(mid), "{} selected", sp_fmt_str(length)).value
                                           : sp_str_lit("Record something first");
      ek_ui_label_pro(ui, sel, &(ek_ui_label_t){ .scale = 0.85f, .no_wrap = true });
      ek_ui_spacer(ui);
      ek_ui_label_pro(ui, fmt_time(b, sizeof(b), s->sel_b - s->view_a), &weak);
    }
    EK_UI_DISABLED_IF(ui, s->recording || s->view_b <= s->view_a) {
      EK_UI_BOX(ui, "actions", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
        if (ek_ui_button_icon(ui, sp_str_lit("play2"), s->playing ? EK_UI_ICON_STOP : EK_UI_ICON_PLAY,
                              s->playing ? sp_str_lit("Stop") : sp_str_lit("Play")).clicked) {
          if (s->playing) play_stop(e, s);
          else play_start(e, s);
        }
        bool whole = s->sel_a == s->view_a && s->sel_b == s->view_b;
        EK_UI_DISABLED_IF(ui, whole) {
          if (ek_ui_button(ui, sp_str_lit("Crop")).clicked) crop(e, s);
        }
        EK_UI_DISABLED_IF(ui, s->view_a == 0 && s->view_b == s->frames) {
          if (ek_ui_button_icon(ui, sp_str_lit("undo"), EK_UI_ICON_REPLY, (sp_str_t){0}).clicked) uncrop(e, s);
        }
        ek_ui_spacer(ui);
        if (ek_ui_segmented(ui, sp_str_lit("format"), format_names, 3, &s->format).changed) settings_write(e, s);
        if (ek_ui_button_accent(ui, sp_str_lit("Save")).clicked) save(e, s);
      }
    }
    EK_UI_BOX(ui, "footer", .direction = EK_UI_ROW, .width = EK_UI_GROW(), .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
      EK_UI_DISABLED_IF(ui, s->recording) {
        mic_menu(e, s, ui);
      }
      sp_str_t status = s->status_len ? (sp_str_t){ .data = s->status, .len = s->status_len }
                                      : sp_str_lit("Drag the handles to keep a part, then Crop");
      ek_ui_label_pro(ui, status, &(ek_ui_label_t){ .scale = 0.85f, .tone = s->status_tone, .weak = !s->status_len,
                                                    .ellipsis = true, .width = EK_UI_GROW() });
    }
  }
}

// ---------------------------------------------------------------------------

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek recorder", .width = (u32)WIN_W, .height = (u32)WIN_H,
                                                    .undecorated = true, .transparent = true, .always_on_top = true })) {
    return NULL;
  }
  app_t *s = EK_PUSH(ek_arena(e), app_t);
  s->take_arena = ek_arena_create((u64)MAX_FRAMES * sizeof(f32) + EK_MB(1));
  s->peak_arena = ek_arena_create((u64)MAX_BLOCKS * sizeof(f32) + EK_MB(1));
  if (!s->take_arena || !s->peak_arena) return NULL;
  s->mono = ek_font_builtin(e, EK_FONT_MONO);
  s->format = FORMAT_WAV;
  mics_refresh(e, s);
  ek_save_set_app(e, "ek", "recorder");
  s->settings = ek_save_read(e, "settings");
  ek_audio_ready(e); // the output opens now, not on the first play
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  app_t *s = state;
  if (!s) return;
  ek_draw_begin(e);
  ek_clear(e, EK_BLANK); // the desktop shows through
  ek_ui_t *ui = ek_ui(e);
  f32 dt = ek_frame_dt(e);
  settings_apply(e, s);

  if (s->recording) {
    record_drain(e, s);
    s->view_b = s->sel_b = s->frames;
    // A muted source sends zeros: say so, and show where to pick another.
    if (!s->no_mic && !s->silent_warned && s->frames > RATE * 3u / 4u && s->heard < SILENT) {
      s->silent_warned = true;
      s->expanded = true;
      c8 buf[256];
      set_status(s, EK_UI_TONE_WARN, sp_fmt_buf(buf, sizeof(buf), "{} sends only silence: muted? Pick another below",
                                                sp_fmt_cstr(s->mic_name)).value);
    }
    if (s->frames >= MAX_FRAMES) {
      record_stop(e, s);
      set_status(s, EK_UI_TONE_WARN, sp_str_lit("Stopped at 20 minutes, the longest take"));
    }
  }
  s->level = EK_MAX(s->recording ? ek_mic_info(e).peak : 0.0f, s->level - dt * 1.5f);
  if (s->playing && sp_atomic_u32_load(&s->players[s->player].done, SP_ATOMIC_ACQUIRE)) play_stop(e, s);

  if (!ek_ui_wants_keyboard(ui)) {
    bool ctrl = (ek_mods(e) & EK_MOD_CTRL) != 0;
    if (ek_key_pressed(e, EK_KEY_R)) s->recording ? record_stop(e, s) : record_start(e, s);
    if (ek_key_pressed(e, EK_KEY_SPACE) && s->frames && !s->recording) s->playing ? play_stop(e, s) : play_start(e, s);
    if (ek_key_pressed(e, EK_KEY_E)) s->expanded = !s->expanded;
    if (ek_key_pressed(e, EK_KEY_C) && !ctrl) crop(e, s);
    if (ek_key_pressed(e, EK_KEY_Z) && ctrl) uncrop(e, s);
    if (ek_key_pressed(e, EK_KEY_S) && ctrl) save(e, s);
    if (ek_key_pressed(e, EK_KEY_Q) && ctrl) ek_quit(e);
  }

  // The editor opens and closes over 1 - 2^(-14 dt): about half a second.
  f32 target = s->expanded ? 1.0f : 0.0f;
  s->open += (target - s->open) * (1.0f - ek_exp2f(-14.0f * dt));
  if (ek_absf(target - s->open) < 0.002f) s->open = target;
  f32 panel_h = BAR_H + s->open * EDITOR_H;

  ek_ui_box_t *panel = ek_ui_box_begin(ui, sp_str_lit("panel"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(PANEL_W), .height = EK_UI_FIXED(panel_h), .direction = EK_UI_COLUMN, .clip = true,
    .background = EK_COLOR(22, 23, 29, 242), .border = EK_COLOR(255, 255, 255, 22), .border_width = 1,
    .radius = RADIUS, .shadow = 12, .shadow_color = EK_COLOR(0, 0, 0, 120), .flags = EK_UI_CLICKABLE,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = { MARGIN, MARGIN } } });
  // The panel's own background moves the window: the window manager takes the drag from here.
  if (ek_ui_signal(ui, panel).pressed) ek_window_drag(e);
  bar(e, s, ui);
  if (s->open > 0.0f) editor(e, s, ui);
  ek_ui_box_end(ui);

  // Only the panel takes the mouse (and the whole window while the microphone list is open); around it the desktop
  // gets it.
  f32 sc = ek_ui_scale(ui);
  ek_rect_t region = ek_ui_popup_is_open(ui, sp_str_lit(MICS_POPUP))
                       ? (ek_rect_t){ 0, 0, WIN_W * sc, WIN_H * sc }
                       : (ek_rect_t){ MARGIN * sc, MARGIN * sc, PANEL_W * sc, panel_h * sc };
  ek_window_set_input_region(e, &region, 1);
  ek_draw_end(e);

  // Idle: sleep until input (a tenth of a second at most, so animations settle).
  bool busy = s->recording || s->playing || s->open != target || s->grab != GRAB_NONE;
  ek_frame_wait_events(e, busy ? 0.0f : 0.1f);
}

void ek_game_shutdown(ek_t *e, void *state) {
  app_t *s = state;
  if (!s) return;
  if (s->settings.v) ek_request_free(e, s->settings);
  play_stop(e, s);
  if (s->recording) ek_mic_stop(e);
  ek_arena_destroy(s->take_arena);
  ek_arena_destroy(s->peak_arena);
}
