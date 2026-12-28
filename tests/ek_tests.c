// Base layer tests. Exit status is the number of failed checks.
#define EK_BASE_ONLY
#include "ek_engine.c"
#include "api/ek_frame_time.h"
#include "text/ek_grid_font.h" // the cooker's: the engine leaves it out
#include "text/ek_grid_font.c"

#define CHECK(x)                                                                              \
  do {                                                                                        \
    if (!(x)) {                                                                               \
      (*failures)++;                                                                          \
      EK_LOG(EK_LOG_ERROR, "test", "{}:{}: CHECK({}) failed", sp_fmt_cstr(__FILE__),          \
             sp_fmt_int(__LINE__), sp_fmt_cstr(#x));                                          \
    }                                                                                         \
  } while (0)

static bool all_zero(const u8 *p, u64 n) {
  for (u64 i = 0; i < n; i++) {
    if (p[i]) return false;
  }
  return true;
}

static void test_arena(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(1));
  CHECK(a != NULL);
  if (!a) return;

  u8 *bytes = ek_arena_push(a, 100, 1);
  CHECK(all_zero(bytes, 100));

  u64 *aligned = EK_PUSH(a, u64);
  CHECK(((uintptr_t)aligned & 7u) == 0);

  // Crosses the first 64 KB commit step.
  u8 *big = ek_arena_push(a, EK_KB(200), 64);
  CHECK(((uintptr_t)big & 63u) == 0);
  CHECK(all_zero(big, EK_KB(200)));
  big[EK_KB(200) - 1] = 1;
  CHECK(a->committed >= a->pos);
  CHECK(a->current == a); // one reservation: never chains

  // A temp scope hands the same memory back, zeroed again.
  ek_temp_t temp = ek_temp_begin(a);
  u8 *scratch = ek_arena_push(a, 32, 16);
  sp_mem_fill_u8(scratch, 32, 0xAB);
  ek_temp_end(temp);
  u8 *again = ek_arena_push(a, 32, 16);
  CHECK(again == scratch);
  CHECK(all_zero(again, 32));

  c8 *cstr = ek_arena_cstr(a, sp_str_lit("ek"));
  CHECK(cstr[0] == 'e' && cstr[1] == 'k' && cstr[2] == '\0');

  u64 floor = (u64)(bytes - (u8 *)a);
  ek_arena_clear(a);
  CHECK(ek_arena_pos(a) == floor);
  CHECK(ek_arena_push(a, 1, 1) == bytes);

  // Snapshot and restore (live loop): preserves aligned structs across mutations and later pushes.
  ek_arena_clear(a);
  u8 *b1 = ek_arena_push(a, 3, 1);
  b1[0] = 0x11; b1[1] = 0x22; b1[2] = 0x33;
  u64 *v1 = EK_PUSH(a, u64); // leaves alignment padding between b1 and v1 (tests ASan unpoison)
  *v1 = 0xCAFEBABE12345678ull;
  ek_arena_t *snap = ek_arena_create(EK_MB(1));
  CHECK(snap != NULL);
  u64 snap_pos = 0, snap_len = 0;
  u8 *snap_bytes = NULL;
  if (snap) {
    CHECK(ek_arena_snapshot(a, snap, &snap_pos, &snap_bytes, &snap_len));
    b1[0] = 0x99;
    *v1 = 0;
    u8 *extra = ek_arena_push(a, EK_KB(128), 64);
    extra[0] = 0xFF;
    CHECK(ek_arena_pos(a) > snap_pos);
    CHECK(ek_arena_restore(a, snap_pos, snap_bytes, snap_len));
    CHECK(ek_arena_pos(a) == snap_pos);
    CHECK(b1[0] == 0x11 && b1[1] == 0x22 && b1[2] == 0x33);
    CHECK(*v1 == 0xCAFEBABE12345678ull);
    ek_arena_destroy(snap);
  }

  ek_arena_destroy(a);
}

// Chained blocks, as on wasm: 64 KB blocks, pushes that span and overflow them.
static void test_arena_chained(u32 *failures) {
  ek_arena_t *a = ek_arena_create_pro(EK_KB(64), EK_KB(64));
  CHECK(a != NULL);
  if (!a) return;

  u8 *first = ek_arena_push(a, EK_KB(40), 16);
  ek_temp_t temp = ek_temp_begin(a);
  u8 *second = ek_arena_push(a, EK_KB(40), 16); // doesn't fit: chains a block
  CHECK(a->current != a);
  CHECK(second < first || second >= first + EK_KB(40));
  CHECK(all_zero(second, EK_KB(40)));
  second[EK_KB(40) - 1] = 7;

  u8 *big = ek_arena_push(a, EK_KB(200), 64); // bigger than a block: a block of its own
  CHECK(((uintptr_t)big & 63u) == 0);
  CHECK(all_zero(big, EK_KB(200)));
  big[EK_KB(200) - 1] = 7;
  CHECK(ek_arena_pos(a) > temp.pos);

  ek_temp_end(temp); // frees both chained blocks
  CHECK(a->current == a);
  CHECK(ek_arena_pos(a) == temp.pos);
  first[EK_KB(40) - 1] = 1; // the first block is intact

  u8 *again = ek_arena_push(a, EK_KB(40), 16);
  CHECK(all_zero(again, EK_KB(40)));
  ek_arena_clear(a);
  CHECK(a->current == a);
  ek_arena_destroy(a);
}

static void test_pool(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(1));
  ek_pool_t pool;
  ek_pool_init(&pool, a, 2);

  u32 h1 = ek_pool_alloc(&pool);
  u32 h2 = ek_pool_alloc(&pool);
  CHECK(h1 != 0 && h2 != 0 && h1 != h2);
  CHECK(ek_pool_alloc(&pool) == 0); // full
  CHECK(ek_pool_alive(&pool, h1) && ek_pool_alive(&pool, h2));
  CHECK(!ek_pool_alive(&pool, 0));

  // Freeing makes old copies stale; the slot comes back with a new generation.
  ek_pool_free(&pool, h1);
  CHECK(!ek_pool_alive(&pool, h1));
  u32 h3 = ek_pool_alloc(&pool);
  CHECK(ek_handle_index(h3) == ek_handle_index(h1));
  CHECK(h3 != h1);
  CHECK(ek_pool_alive(&pool, h3) && !ek_pool_alive(&pool, h1));

  // The generation wraps past its maximum to 1, never to 0.
  pool.generations[ek_handle_index(h2)] = EK_HANDLE_GEN_MAX;
  u32 h_max = (EK_HANDLE_GEN_MAX << EK_HANDLE_INDEX_BITS) | ek_handle_index(h2);
  ek_pool_free(&pool, h_max);
  u32 h4 = ek_pool_alloc(&pool);
  CHECK(h4 == ((1u << EK_HANDLE_INDEX_BITS) | ek_handle_index(h2)));
  CHECK(h4 != 0);

  ek_arena_destroy(a);
}

static void test_event_queue(u32 *failures) {
  ek_event_queue_t q = {0};
  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = 1, .y = 1, .dx = 1, .dy = 0 } });
  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = 3, .y = 2, .dx = 2, .dy = 1 } });
  CHECK(q.count == 1);
  CHECK(q.items[0].mouse.x == 3 && q.items[0].mouse.y == 2);    // latest position
  CHECK(q.items[0].mouse.dx == 3 && q.items[0].mouse.dy == 1);  // motion adds up

  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel.y = 1 });
  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel.y = 1 });
  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_KEY_DOWN, .key.key = EK_KEY_A });
  ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse.dx = 5 });
  CHECK(q.count == 4);
  CHECK(q.items[1].wheel.y == 2);
  CHECK(q.items[3].mouse.dx == 5); // a key between moves keeps them apart

  for (u32 i = 0; i < EK_EVENT_CAPACITY; i++) ek_event_push(&q, (ek_event_t){ .type = EK_EVENT_KEY_UP });
  CHECK(q.count == EK_EVENT_CAPACITY);
  CHECK(q.dropped == 4);
}

static ek_event_t key_ev(ek_event_type_t type, ek_key_t key, u32 mods, bool repeat) {
  return (ek_event_t){ .type = type, .key = { .key = key, .mods = mods, .repeat = repeat } };
}

// One frame of input from a list of events.
static void input_frame(ek_input_t *in, const ek_event_t *events, u32 count) {
  ek_input_update(in, (ek_events_t){ .items = events, .count = count });
}

static void test_input(u32 *failures) {
  ek_input_t in = {0};

  // Held across frames: pressed only in the first.
  ek_event_t a_down[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_A, 0, false) };
  input_frame(&in, a_down, 1);
  CHECK(in.keys[EK_KEY_A].down && ek_button_pressed(in.keys[EK_KEY_A]) && !ek_button_released(in.keys[EK_KEY_A]));
  input_frame(&in, NULL, 0);
  CHECK(in.keys[EK_KEY_A].down && !ek_button_pressed(in.keys[EK_KEY_A]));

  // OS repeats (and a second down for a held key) are repeats, not presses.
  ek_event_t a_repeat[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_A, 0, true), key_ev(EK_EVENT_KEY_DOWN, EK_KEY_A, 0, false) };
  input_frame(&in, a_repeat, 2);
  CHECK(in.keys[EK_KEY_A].repeats == 2 && ek_button_presses(in.keys[EK_KEY_A]) == 0);

  ek_event_t a_up[] = { key_ev(EK_EVENT_KEY_UP, EK_KEY_A, 0, false) };
  input_frame(&in, a_up, 1);
  CHECK(!in.keys[EK_KEY_A].down && ek_button_released(in.keys[EK_KEY_A]) && in.keys[EK_KEY_A].repeats == 0);

  // A tap inside one frame, and two taps: Handmade Hero's transition counts.
  ek_event_t tap[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_B, 0, false), key_ev(EK_EVENT_KEY_UP, EK_KEY_B, 0, false) };
  input_frame(&in, tap, 2);
  CHECK(!in.keys[EK_KEY_B].down && ek_button_presses(in.keys[EK_KEY_B]) == 1 && ek_button_releases(in.keys[EK_KEY_B]) == 1);
  ek_event_t two_taps[] = { tap[0], tap[1], tap[0], tap[1], tap[0] };
  input_frame(&in, two_taps, 5); // ends down
  CHECK(in.keys[EK_KEY_B].down && ek_button_presses(in.keys[EK_KEY_B]) == 3 && ek_button_releases(in.keys[EK_KEY_B]) == 2);
  input_frame(&in, a_up, 1); // a stray up for a key that isn't held changes nothing
  CHECK(!ek_button_released(in.keys[EK_KEY_A]));

  // Modifiers: held from keys, locks toggled by their own press.
  ek_event_t shift[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_LEFT_SHIFT, 0, false) };
  input_frame(&in, shift, 1);
  CHECK(in.mods == EK_MOD_SHIFT);
  ek_event_t caps[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_CAPS_LOCK, EK_MOD_SHIFT, false),
                        key_ev(EK_EVENT_KEY_UP, EK_KEY_CAPS_LOCK, EK_MOD_SHIFT | EK_MOD_CAPS_LOCK, false),
                        key_ev(EK_EVENT_KEY_UP, EK_KEY_LEFT_SHIFT, EK_MOD_SHIFT | EK_MOD_CAPS_LOCK, false) };
  input_frame(&in, caps, 3);
  CHECK(in.mods == EK_MOD_CAPS_LOCK);
  ek_event_t caps_off[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_CAPS_LOCK, EK_MOD_CAPS_LOCK, false) };
  input_frame(&in, caps_off, 1);
  CHECK(in.mods == 0);

  // Focus loss lets go of everything, mouse buttons included.
  ek_event_t grab[] = { key_ev(EK_EVENT_KEY_DOWN, EK_KEY_W, 0, false),
                        { .type = EK_EVENT_MOUSE_DOWN, .mouse = { .x = 10, .y = 20, .button = EK_MOUSE_RIGHT } },
                        { .type = EK_EVENT_FOCUS_LOST } };
  input_frame(&in, grab, 3);
  CHECK(!in.keys[EK_KEY_W].down && ek_button_pressed(in.keys[EK_KEY_W]) && !in.keys[EK_KEY_CAPS_LOCK].down);
  CHECK(!in.mouse[EK_MOUSE_RIGHT].down && ek_button_pressed(in.mouse[EK_MOUSE_RIGHT]));
  CHECK(in.mouse_pos.x == 10 && in.mouse_pos.y == 20);

  // Mouse motion and wheel add up within a frame and reset after it.
  ek_event_t motion[] = { { .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = 5, .y = 6, .dx = 1, .dy = 2 } },
                          { .type = EK_EVENT_MOUSE_WHEEL, .wheel = { .y = 1 } },
                          { .type = EK_EVENT_KEY_DOWN, .key = { .key = EK_KEY_X } },
                          { .type = EK_EVENT_MOUSE_MOVED, .mouse = { .x = 7, .y = 9, .dx = 2, .dy = 3 } },
                          { .type = EK_EVENT_MOUSE_WHEEL, .wheel = { .x = 0.5f, .y = -0.25f } } };
  input_frame(&in, motion, 5);
  CHECK(in.mouse_pos.x == 7 && in.mouse_pos.y == 9);
  CHECK(in.mouse_delta.x == 3 && in.mouse_delta.y == 5);
  CHECK(in.wheel.x == 0.5f && in.wheel.y == 0.75f);
  input_frame(&in, NULL, 0);
  CHECK(in.mouse_delta.x == 0 && in.wheel.y == 0 && in.mouse_pos.x == 7);

  // Text: UTF-8 per frame; overflow is counted, never split mid-character.
  ek_event_t text[] = { { .type = EK_EVENT_TEXT, .text = { 'h' } }, { .type = EK_EVENT_TEXT, .text = { 0xE9 } },
                        { .type = EK_EVENT_TEXT, .text = { 0x1F600 } } };
  input_frame(&in, text, 3);
  CHECK(in.text_len == 7 && sp_str_equal((sp_str_t){ .data = in.text, .len = in.text_len },
                                         sp_str_lit("h\xC3\xA9\xF0\x9F\x98\x80")));
  ek_event_t flood[EK_INPUT_TEXT_CAPACITY / 4 + 1];
  for (u32 i = 0; i < EK_ARRAY_COUNT(flood); i++) flood[i] = (ek_event_t){ .type = EK_EVENT_TEXT, .text = { 0x1F600 } };
  input_frame(&in, flood, EK_ARRAY_COUNT(flood));
  CHECK(in.text_len == EK_INPUT_TEXT_CAPACITY && in.text_dropped == 4);

  // Quit requests last one frame; unknown keys and buttons are ignored.
  ek_event_t odd[] = { { .type = EK_EVENT_QUIT_REQUESTED }, key_ev(EK_EVENT_KEY_DOWN, (ek_key_t)9999, 0, false),
                       { .type = EK_EVENT_MOUSE_DOWN, .mouse = { .button = (ek_mouse_button_t)77 } } };
  input_frame(&in, odd, 3);
  CHECK(in.quit_requested && in.text_len == 0);
  input_frame(&in, NULL, 0);
  CHECK(!in.quit_requested);
}

static void test_hash_image(u32 *failures) {
  CHECK(ek_crc32(0, "123456789", 9) == 0xCBF43926u);
  CHECK(ek_crc32(ek_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926u); // continued
  CHECK(ek_adler32(1, "Wikipedia", 9) == 0x11E60398u);

  ek_arena_t *a = ek_arena_create(EK_MB(64));
  ek_arena_t *scratch = ek_arena_create(EK_MB(64));
  CHECK(a && scratch);
  if (!a || !scratch) return;
  u32 w = 97, h = 61; // odd sizes: no row lines up with anything
  u8 *px = ek_arena_push(a, (u64)w * h * 4, 16);
  for (u32 y = 0; y < h; y++) {
    for (u32 x = 0; x < w; x++) {
      u8 *p = px + ((u64)y * w + x) * 4;
      p[0] = (u8)(x * 3);
      p[1] = (u8)(y * 5);
      p[2] = (u8)((x / 8 + y / 8) % 2 ? 200 : 20);
      p[3] = 255;
    }
  }
  ek_image_t image = { .rgba = px, .width = w, .height = h };
  sp_mem_slice_t png = ek_image_encode(a, scratch, image, NULL);
  ek_image_t back;
  ek_err_t err = ek_image_decode(a, scratch, png, &back);
  if (err == EK_ERR_UNSUPPORTED) { // the web build has no images yet
    ek_arena_destroy(scratch);
    ek_arena_destroy(a);
    return;
  }
  // PNG round trip, opaque (written as RGB) and with alpha (RGBA): the same pixels.
  CHECK(png.len > 8 && png.data[0] == 0x89 && png.data[1] == 'P' && png.data[25] == 2);
  CHECK(png.len < (u64)w * h * 3); // it compresses
  CHECK(err == EK_OK && back.width == w && back.height == h && sp_mem_is_equal(back.rgba, px, (u64)w * h * 4));
  px[3] = 128;
  png = ek_image_encode(a, scratch, image, NULL);
  CHECK(png.len > 25 && png.data[25] == 6);
  CHECK(ek_image_decode(a, scratch, png, &back) == EK_OK && sp_mem_is_equal(back.rgba, px, (u64)w * h * 4));
  CHECK(ek_image_encode(a, scratch, (ek_image_t){ .rgba = px, .width = 0, .height = h }, NULL).len == 0);
  // Not an image: an error, not a crash.
  CHECK(ek_image_decode(a, scratch, (sp_mem_slice_t){ .data = (u8 *)"hello", .len = 5 }, &back) == EK_ERR_INVALID_DATA);
  ek_arena_destroy(scratch);
  ek_arena_destroy(a);
}

static bool f32_same(f32 a, f32 b) {
  u32 x, y;
  EK_MEM_COPY(&x, &a, 4);
  EK_MEM_COPY(&y, &b, 4);
  return x == y;
}

static bool event_same(const ek_event_t *a, const ek_event_t *b) {
  if (a->type != b->type) return false;
  switch (a->type) {
    case EK_EVENT_WINDOW_RESIZED: return a->resize.width == b->resize.width && a->resize.height == b->resize.height;
    case EK_EVENT_WINDOW_SCALE_CHANGED: return f32_same(a->scale.scale, b->scale.scale);
    case EK_EVENT_KEY_DOWN:
    case EK_EVENT_KEY_UP: return a->key.key == b->key.key && a->key.mods == b->key.mods && a->key.repeat == b->key.repeat;
    case EK_EVENT_TEXT: return a->text.codepoint == b->text.codepoint;
    case EK_EVENT_MOUSE_MOVED:
    case EK_EVENT_MOUSE_DOWN:
    case EK_EVENT_MOUSE_UP:
    case EK_EVENT_MOUSE_ENTERED:
    case EK_EVENT_MOUSE_LEFT:
      return f32_same(a->mouse.x, b->mouse.x) && f32_same(a->mouse.y, b->mouse.y) && f32_same(a->mouse.dx, b->mouse.dx) &&
             f32_same(a->mouse.dy, b->mouse.dy) && a->mouse.button == b->mouse.button && a->mouse.mods == b->mouse.mods;
    case EK_EVENT_MOUSE_WHEEL: return f32_same(a->wheel.x, b->wheel.x) && f32_same(a->wheel.y, b->wheel.y);
    case EK_EVENT_PAD_CONNECTED:
    case EK_EVENT_PAD_DISCONNECTED:
    case EK_EVENT_PAD_DOWN:
    case EK_EVENT_PAD_UP:
    case EK_EVENT_PAD_AXIS:
      return a->pad.slot == b->pad.slot && a->pad.index == b->pad.index && f32_same(a->pad.value, b->pad.value) &&
             a->pad.kind == b->pad.kind && a->pad.caps == b->pad.caps;
    case EK_EVENT_FILE_DROPPED:
      return f32_same(a->drop.x, b->drop.x) && f32_same(a->drop.y, b->drop.y) && a->drop.path == b->drop.path;
    default: return true;
  }
}

static void test_script(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(64));
  ek_arena_t *scratch = ek_arena_create(EK_MB(64));
  CHECK(a && scratch);
  if (!a || !scratch) return;

  // Floats round-trip bit for bit, in short decimals where they exist.
  c8 buf[32];
  CHECK(sp_str_equal_cstr(ek_f32_to_text(480.0f, buf), "480"));
  CHECK(sp_str_equal_cstr(ek_f32_to_text(-0.25f, buf), "-0.25"));
  CHECK(sp_str_equal_cstr(ek_f32_to_text(0.1f, buf), "0.1"));
  f32 samples[] = { 0.0f, -0.0f, 1.0f / 60.0f, 0.016667123f, 1.0f / 3.0f, 1e-7f, 123456.789f, 3.4e38f, 1e-40f, -77.125f };
  bool all = true;
  for (u32 i = 0; i < EK_ARRAY_COUNT(samples); i++) {
    f32 back = 0;
    all &= ek_f32_from_text(ek_f32_to_text(samples[i], buf), &back) && f32_same(back, samples[i]);
  }
  u32 seed = 7;
  for (u32 i = 0; i < 20000; i++) { // random bit patterns, NaNs and infinities included
    seed = seed * 1664525u + 1013904223u;
    f32 v;
    EK_MEM_COPY(&v, &seed, 4);
    f32 back = 0;
    all &= ek_f32_from_text(ek_f32_to_text(v, buf), &back) && f32_same(back, v);
  }
  CHECK(all);
  f32 x = 0;
  CHECK(!ek_f32_from_text(sp_str_lit("1.2.3"), &x) && !ek_f32_from_text(sp_str_lit(""), &x));
  CHECK(!ek_f32_from_text(sp_str_lit("bits:12345G78"), &x));

  // Hand-written: relative frames, sugar, defaults, out-of-order lines.
  sp_str_t text = sp_str_lit(
    "# a test\n"
    "0 key a mods shift\n"
    "+2 text \"h\\u{E9}\\\"\"   # comment after\n"
    "1 mouse_move 10 20\n"
    "+0 mouse_move 15 22\n"
    "+0 click right\n"
    "5 dt 0.5\n"
    "5 screenshot \"out/my shot.png\"\n"
    "6 fps 30\n"
    "7 quit\n");
  ek_script_t sc;
  ek_script_error_t err;
  CHECK(ek_script_parse(a, scratch, text, &sc, &err) == EK_OK);
  // frame 0: key down; 1: key up, 2 moves, right down; 2: 3 text (its line is first), right up; 5: dt, shot;
  // 6: dt; 7: quit
  CHECK(sc.count == 13);
  if (sc.count == 13) {
    const ek_script_item_t *it = sc.items;
    CHECK(it[0].frame == 0 && it[0].event.type == EK_EVENT_KEY_DOWN && it[0].event.key.key == EK_KEY_A &&
          it[0].event.key.mods == EK_MOD_SHIFT);
    CHECK(it[1].frame == 1 && it[1].event.type == EK_EVENT_KEY_UP); // the key's up, before frame 1's lines
    CHECK(it[2].frame == 1 && it[2].event.mouse.dx == 10 && it[2].event.mouse.dy == 20);
    CHECK(it[3].event.mouse.dx == 5 && it[3].event.mouse.dy == 2);
    CHECK(it[4].event.type == EK_EVENT_MOUSE_DOWN && it[4].event.mouse.button == EK_MOUSE_RIGHT && it[4].event.mouse.x == 15);
    CHECK(it[5].frame == 2 && it[5].event.text.codepoint == 'h' && it[6].event.text.codepoint == 0xE9 &&
          it[7].event.text.codepoint == '"');
    CHECK(it[8].frame == 2 && it[8].event.type == EK_EVENT_MOUSE_UP);
    CHECK(it[9].frame == 5 && it[9].kind == EK_SCRIPT_DT && it[9].dt == 0.5f);
    CHECK(it[10].kind == EK_SCRIPT_SCREENSHOT && sp_str_equal_cstr(it[10].path, "out/my shot.png"));
    CHECK(it[11].frame == 6 && f32_same(it[11].dt, (f32)(1.0 / 30.0)));
    CHECK(it[12].frame == 7 && it[12].event.type == EK_EVENT_QUIT_REQUESTED);
  }

  // Errors name the line.
  CHECK(ek_script_parse(a, scratch, sp_str_lit("0 quit\n3 key_down NOPE\n"), &sc, &err) == EK_ERR_INVALID_DATA);
  CHECK(err.line == 2);
  CHECK(ek_script_parse(a, scratch, sp_str_lit("0 text \"open\n"), &sc, &err) == EK_ERR_INVALID_DATA && err.line == 1);
  CHECK(ek_script_parse(a, scratch, sp_str_lit("x quit\n"), &sc, &err) == EK_ERR_INVALID_DATA);
  CHECK(ek_script_parse(a, scratch, sp_str_lit("1 jump\n"), &sc, &err) == EK_ERR_INVALID_DATA);
  CHECK(ek_script_parse(a, scratch, sp_str_lit("\n# only comments\n\n"), &sc, &err) == EK_OK && sc.count == 0);

  // Every event type survives write -> parse unchanged.
  ek_event_t evs[] = {
    { .type = EK_EVENT_WINDOW_RESIZED, .resize = { 1920, 1080 } },
    { .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = 1.5f },
    { .type = EK_EVENT_FOCUS_GAINED },
    { .type = EK_EVENT_KEY_DOWN, .key = { EK_KEY_LEFT_SHIFT, EK_MOD_NUM_LOCK, false } },
    { .type = EK_EVENT_KEY_DOWN, .key = { EK_KEY_KP_ENTER, EK_MOD_SHIFT | EK_MOD_CTRL | EK_MOD_CAPS_LOCK, true } },
    { .type = EK_EVENT_TEXT, .text = { 'x' } },
    { .type = EK_EVENT_TEXT, .text = { '\n' } },
    { .type = EK_EVENT_TEXT, .text = { 0x1F600 } },
    { .type = EK_EVENT_KEY_UP, .key = { EK_KEY_LEFT_SHIFT, EK_MOD_SHIFT, false } },
    { .type = EK_EVENT_MOUSE_MOVED, .mouse = { 100.5f, 2.25f, 1.0f / 3.0f, -7.0f, 0, 0 } },
    { .type = EK_EVENT_MOUSE_DOWN, .mouse = { 100.5f, 2.25f, 0, 0, EK_MOUSE_FORWARD, EK_MOD_ALT } },
    { .type = EK_EVENT_MOUSE_UP, .mouse = { 100.5f, 2.25f, 0, 0, EK_MOUSE_FORWARD, 0 } },
    { .type = EK_EVENT_MOUSE_WHEEL, .wheel = { 0.1f, -3.0f } },
    { .type = EK_EVENT_MOUSE_LEFT, .mouse = { -1.0f, 5.0f, 0, 0, 0, 0 } },
    { .type = EK_EVENT_MOUSE_ENTERED, .mouse = { 3.0f, 4.0f, 0, 0, 0, 0 } },
    { .type = EK_EVENT_WINDOW_STATE_CHANGED },
    { .type = EK_EVENT_PAD_CONNECTED, .pad = { .slot = 3, .kind = EK_PAD_KIND_PS5, .caps = EK_PAD_CAP_RUMBLE | EK_PAD_CAP_MOTION } },
    { .type = EK_EVENT_PAD_DOWN, .pad = { .slot = 3, .index = EK_PAD_RIGHT_PADDLE2 } },
    { .type = EK_EVENT_PAD_AXIS, .pad = { .slot = 3, .index = EK_PAD_AXIS_GYRO_Z, .value = -0.123456789f } },
    { .type = EK_EVENT_PAD_UP, .pad = { .slot = 3, .index = EK_PAD_SOUTH } },
    { .type = EK_EVENT_PAD_DISCONNECTED, .pad = { .slot = 3 } },
    { .type = EK_EVENT_FOCUS_LOST },
    { .type = EK_EVENT_QUIT_REQUESTED },
  };
  c8 out[4096];
  ek_script_text_t o = { .data = out, .cap = sizeof(out) };
  ek_script_write_header(&o, 640, 360, 2.0f);
  ek_script_write_frame(&o, 0, 0.016667123f, EK_SCRIPT_DEFAULT_DT, (ek_events_t){ .items = evs, .count = 3 });
  ek_script_write_frame(&o, 1, 0.016667123f, 0.016667123f, (ek_events_t){ .items = evs + 3, .count = EK_ARRAY_COUNT(evs) - 3 });
  CHECK(!o.full);
  CHECK(ek_script_parse(a, scratch, (sp_str_t){ .data = out, .len = (u32)o.len }, &sc, &err) == EK_OK);
  CHECK(sc.count == 2 + 1 + EK_ARRAY_COUNT(evs)); // header resize + scale, one dt, the events
  bool same = sc.count == 2 + 1 + EK_ARRAY_COUNT(evs) && sc.items[0].event.resize.width == 640 &&
              sc.items[1].event.scale.scale == 2.0f && sc.items[2].kind == EK_SCRIPT_DT &&
              f32_same(sc.items[2].dt, 0.016667123f);
  for (u32 i = 0; same && i < EK_ARRAY_COUNT(evs); i++) {
    const ek_script_item_t *it = &sc.items[3 + i];
    same &= it->kind == EK_SCRIPT_EVENT && it->frame == (i < 3 ? 0u : 1u);
    same &= event_same(&it->event, &evs[i]);
  }
  CHECK(same);

  // A full buffer says so rather than cutting a line short silently.
  c8 tiny[16];
  ek_script_text_t t = { .data = tiny, .cap = sizeof(tiny) };
  ek_script_write_frame(&t, 123, 0.5f, 0.25f, (ek_events_t){ .items = evs, .count = 3 });
  CHECK(t.full);

  ek_arena_destroy(scratch);
  ek_arena_destroy(a);
}

// The slot table and the Sony parser, fed made-up reports.
static void test_pads(u32 *failures) {
  ek_pads_t pads = {0};
  ek_event_queue_t q = {0};
  ek_pad_info_t info = { .kind = EK_PAD_KIND_XBOX, .caps = EK_PAD_CAP_RUMBLE };
  sp_mem_copy(info.name, "test pad", 9);
  u32 a = ek_pads_attach(&pads, &q, 111, &info);
  u32 b = ek_pads_attach(&pads, &q, 222, &info);
  CHECK(a == 0 && b == 1 && q.count == 2 && q.items[0].type == EK_EVENT_PAD_CONNECTED && q.items[1].pad.slot == 1);
  ek_pads_button(&pads, &q, a, EK_PAD_SOUTH, true);
  ek_pads_button(&pads, &q, a, EK_PAD_SOUTH, true); // no change, no event
  ek_pads_axis(&pads, a, EK_PAD_AXIS_LEFT_X, 0.25f);
  ek_pads_axis(&pads, a, EK_PAD_AXIS_LEFT_X, 0.5f);  // only the latest reaches the flush
  ek_pads_flush(&pads, &q);
  ek_pads_flush(&pads, &q);                           // nothing new
  CHECK(q.count == 4 && q.items[2].type == EK_EVENT_PAD_DOWN && q.items[3].type == EK_EVENT_PAD_AXIS &&
        q.items[3].pad.value == 0.5f);
  q.count = 0;
  ek_pads_detach(&pads, &q, a); // a held button is let go first
  CHECK(q.count == 2 && q.items[0].type == EK_EVENT_PAD_UP && q.items[1].type == EK_EVENT_PAD_DISCONNECTED);
  // A new device takes a never-used slot; the old one gets its slot back.
  CHECK(ek_pads_attach(&pads, &q, 333, &info) == 2);
  CHECK(ek_pads_attach(&pads, &q, 111, &info) == 0);
  CHECK(sp_cstr_equal(ek_pads_info(&pads, 0).name, "test pad") && ek_pads_info(&pads, 0).connected);
  CHECK(sp_cstr_equal(ek_pad_button_label(EK_PAD_KIND_PS5, EK_PAD_SOUTH), "Cross") &&
        sp_cstr_equal(ek_pad_button_label(EK_PAD_KIND_SWITCH, EK_PAD_EAST), "A") &&
        sp_cstr_equal(ek_pad_button_label(EK_PAD_KIND_XBOX, EK_PAD_WEST), "X"));

  // DualSense over USB: report 0x01, state from byte 1.
  ek_pads_t ps_pads = {0};
  q.count = 0;
  info = (ek_pad_info_t){ .kind = EK_PAD_KIND_PS5, .caps = ek_ps_caps() };
  u32 slot = ek_pads_attach(&ps_pads, &q, 5, &info);
  ek_ps_t ps;
  ek_ps_init(&ps, EK_PAD_KIND_PS5, false, slot);
  u8 r[64] = { 0x01 };
  u8 *st = r + 1;
  st[0] = 255;  // left x: right
  st[1] = 0;    // left y: up
  st[2] = 128;
  st[3] = 128;
  st[4] = 255;  // L2 analog
  st[7] = 0x20 | 2; // Cross, hat right
  st[8] = 0x04 | 0x20; // L2 digital, Options
  st[9] = 0x04; // mute
  // gyro x = 160 counts (10 deg/s at the default 16 counts per deg/s); accel y = 8192 (1 g)
  st[15] = 160;
  st[23] = 0x00; st[24] = 0x20;
  st[32] = 0x7F; // finger 1 down at x 960, y 535: middle of the pad
  st[33] = 960 & 0xFF; st[34] = (u8)((960 >> 8) | ((535 & 0x0F) << 4)); st[35] = (u8)(535 >> 4);
  st[36] = 0x80; // finger 2 up
  ek_ps_input(&ps, &ps_pads, &q, r, sizeof(r));
  ek_pads_flush(&ps_pads, &q);
  ek_input_t in = {0};
  ek_input_update(&in, (ek_events_t){ .items = q.items, .count = q.count });
  const ek_pad_state_t *p = &in.pads[slot];
  CHECK(p->connected && p->kind == EK_PAD_KIND_PS5 && (p->caps & EK_PAD_CAP_MOTION));
  CHECK(p->buttons[EK_PAD_SOUTH].down && p->buttons[EK_PAD_DPAD_RIGHT].down && !p->buttons[EK_PAD_DPAD_UP].down);
  CHECK(p->buttons[EK_PAD_LEFT_TRIGGER].down && p->buttons[EK_PAD_START].down && p->buttons[EK_PAD_MISC].down);
  CHECK(p->axes[EK_PAD_AXIS_LEFT_X] == 1.0f && p->axes[EK_PAD_AXIS_LEFT_Y] == -1.0f && p->axes[EK_PAD_AXIS_LEFT_TRIGGER] == 1.0f);
  f32 gyro = p->axes[EK_PAD_AXIS_GYRO_X], accel = p->axes[EK_PAD_AXIS_ACCEL_Y];
  CHECK(gyro > 0.1740f && gyro < 0.1750f);    // 10 deg/s = 0.1745 rad/s
  CHECK(accel > 9.80f && accel < 9.81f);      // 1 g
  CHECK(p->buttons[EK_PAD_TOUCH1].down && !p->buttons[EK_PAD_TOUCH2].down);
  CHECK(p->axes[EK_PAD_AXIS_TOUCH1_X] == 0.5f && p->axes[EK_PAD_AXIS_TOUCH1_Y] == 0.5f);
  // A disconnect (as a script sends it: no PAD_UPs first) still lets go of everything.
  ek_event_t gone = { .type = EK_EVENT_PAD_DISCONNECTED, .pad = { .slot = slot } };
  ek_input_update(&in, (ek_events_t){ .items = &gone, .count = 1 });
  CHECK(!p->connected && !p->buttons[EK_PAD_SOUTH].down && ek_button_released(p->buttons[EK_PAD_SOUTH]));
  CHECK(p->axes[EK_PAD_AXIS_LEFT_X] == 0.0f);

  // Bluetooth output: report 0x31, 78 bytes, CRC-32 of 0xA2 + the report at the end.
  ek_ps_init(&ps, EK_PAD_KIND_PS5, true, 1);
  ek_ps_rumble(&ps, 1.0f, 0.5f);
  ek_ps_light(&ps, 10, 20, 30);
  u8 out[EK_PS_REPORT_MAX];
  u64 n = ek_ps_output(&ps, out);
  u8 header = 0xA2;
  u32 crc = ek_crc32(ek_crc32(0, &header, 1), out, 74);
  CHECK(n == 78 && out[0] == 0x31 && out[3 + 3] == 127 && out[3 + 2] == 64 && out[3 + 44] == 10 && out[3 + 46] == 30);
  CHECK(out[74] == (u8)crc && out[77] == (u8)(crc >> 24));
  CHECK(ek_ps_output(&ps, out) == 0); // nothing changed since
}

static bool hex_is(ek_arena_t *a, const u8 *bytes, u64 n, const c8 *want) {
  return sp_str_equal_cstr(ek_hex(a, bytes, n), want);
}

// Published test vectors (RFC 1321, FIPS 180 examples, RFC 4648).
static void test_digests(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(64));
  if (!a) return;
  CHECK(hex_is(a, ek_md5("", 0).bytes, 16, "d41d8cd98f00b204e9800998ecf8427e"));
  CHECK(hex_is(a, ek_md5("abc", 3).bytes, 16, "900150983cd24fb0d6963f7d28e17f72"));
  CHECK(hex_is(a, ek_sha1("abc", 3).bytes, 20, "a9993e364706816aba3e25717850c26c9cd0d89d"));
  CHECK(hex_is(a, ek_sha256("abc", 3).bytes, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK(hex_is(a, ek_sha256("", 0).bytes, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  const c8 *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"; // 56 bytes: padding needs a second block
  CHECK(hex_is(a, ek_sha1(two, 56).bytes, 20, "84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
  CHECK(hex_is(a, ek_sha256(two, 56).bytes, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  // A million 'a', fed in uneven pieces.
  u8 *million = ek_arena_push(a, 1000000, 16);
  sp_mem_fill_u8(million, 1000000, 'a');
  ek_digest_ctx_t ctx;
  ek_sha256_begin(&ctx);
  for (u32 at = 0; at < 1000000;) {
    u32 n = EK_MIN(1000000u - at, 1u + at % 333u);
    ek_sha256_update(&ctx, million + at, n);
    at += n;
  }
  CHECK(hex_is(a, ek_sha256_end(&ctx).bytes, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
  CHECK(hex_is(a, ek_md5(million, 1000000).bytes, 16, "7707d6ae4e027c70eea2a935c2296f21"));
  CHECK(hex_is(a, ek_sha1(million, 1000000).bytes, 20, "34aa973cd4c4daa4f61eeb2bdbad27316534016f"));

  const c8 *plain[] = { "", "f", "fo", "foo", "foob", "fooba", "foobar" };
  const c8 *coded[] = { "", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy" };
  bool b64 = true;
  for (u32 i = 0; i < 7; i++) {
    sp_mem_slice_t in = { .data = (u8 *)plain[i], .len = sp_cstr_len(plain[i]) };
    b64 &= sp_str_equal_cstr(ek_base64_encode(a, in), coded[i]);
    sp_mem_slice_t back;
    b64 &= ek_base64_decode(a, sp_cstr_as_str(coded[i]), &back) == EK_OK && back.len == in.len &&
           sp_mem_is_equal(back.data, in.data, in.len);
  }
  CHECK(b64);
  sp_mem_slice_t back;
  CHECK(ek_base64_decode(a, sp_str_lit("Zm9v\r\nYmFy"), &back) == EK_OK && back.len == 6); // line breaks skipped
  CHECK(ek_base64_decode(a, sp_str_lit("Zm9vYg"), &back) == EK_OK && back.len == 4);      // padding optional
  CHECK(ek_base64_decode(a, sp_str_lit("Zm9v!"), &back) == EK_ERR_INVALID_DATA);
  CHECK(ek_base64_decode(a, sp_str_lit("Zg==Zg=="), &back) == EK_ERR_INVALID_DATA);     // data after padding
  CHECK(ek_base64_decode(a, sp_str_lit("Z"), &back) == EK_ERR_INVALID_DATA);            // a lone sixth
  ek_arena_destroy(a);
}

static void test_random(u32 *failures) {
  // pcg32_srandom_r(42, 54): the reference implementation's demo output.
  ek_rng_t rng = ek_rng_seed(42, 54);
  const u32 want[6] = { 0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu };
  bool same = true;
  for (u32 i = 0; i < 6; i++) same &= ek_rng_u32(&rng) == want[i];
  CHECK(same);
  // Other streams of the same seed differ.
  ek_rng_t a = ek_rng_seed(42, 1), b = ek_rng_seed(42, 2);
  CHECK(ek_rng_u32(&a) != ek_rng_u32(&b));

  // Ranges: inclusive, all values hit, roughly even (6 buckets, 60000 draws).
  rng = ek_rng_seed(7, 0);
  u32 hits[6] = {0};
  bool inside = true;
  for (u32 i = 0; i < 60000; i++) {
    s32 v = ek_rng_range(&rng, -2, 3);
    inside &= v >= -2 && v <= 3;
    if (v >= -2 && v <= 3) hits[v + 2]++;
  }
  CHECK(inside);
  for (u32 i = 0; i < 6; i++) CHECK(hits[i] > 9500 && hits[i] < 10500);
  CHECK(ek_rng_range(&rng, 5, 5) == 5 && ek_rng_below(&rng, 0) == 0);
  s32 lo = 0, hi = 0;
  for (u32 i = 0; i < 1000; i++) { // the whole s32 range must not crash or clamp
    s32 v = ek_rng_range(&rng, INT32_MIN, INT32_MAX);
    lo = EK_MIN(lo, v);
    hi = EK_MAX(hi, v);
  }
  CHECK(lo < -1000000000 && hi > 1000000000);
  f32 f = 0.0f;
  bool unit = true;
  for (u32 i = 0; i < 10000; i++) {
    f = ek_rng_f32(&rng);
    unit &= f >= 0.0f && f < 1.0f;
  }
  CHECK(unit);

  // Samples: distinct, in range, every value when count == range.
  ek_arena_t *arena = ek_arena_create(EK_MB(16)), *scratch = ek_arena_create(EK_MB(16));
  if (!arena || !scratch) return;
  s32 *all = ek_rng_sample(&rng, arena, scratch, 100, 1, 100);
  bool seen[101] = {0};
  bool distinct = all != NULL;
  for (u32 i = 0; all && i < 100; i++) {
    distinct &= all[i] >= 1 && all[i] <= 100 && !seen[all[i]];
    if (all[i] >= 1 && all[i] <= 100) seen[all[i]] = true;
  }
  CHECK(distinct);
  s32 *few = ek_rng_sample(&rng, arena, scratch, 5, 1000000, 2000000000);
  CHECK(few && few[0] >= 1000000 && few[0] != few[1]);
  CHECK(ek_rng_sample(&rng, arena, scratch, 11, 0, 9) == NULL);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);

  // Stateless: the same input, the same number; neighbours differ.
  CHECK(ek_hash_rand(9, 100) == ek_hash_rand(9, 100) && ek_hash_rand(9, 100) != ek_hash_rand(9, 101) &&
        ek_hash_rand(9, 100) != ek_hash_rand(10, 100));
}

// A zlib stream from Python's zlib (level 9): our inflate against another encoder.
static const u8 python_zlib[62] = {
  0x78, 0xda, 0x4b, 0xcd, 0x56, 0x48, 0xcd, 0x4b, 0xcf, 0xcc, 0x4b, 0xb5, 0x52, 0x28, 0xc9, 0x48, 0x55, 0x28, 0x2c, 0xcd, 0x4c,
  0xce, 0x56, 0x48, 0x2a, 0xca, 0x2f, 0xcf, 0x53, 0x48, 0xcb, 0xaf, 0x50, 0xc8, 0x2a, 0xcd, 0x2d, 0x28, 0x56, 0xc8, 0x2f, 0x4b,
  0x2d, 0x02, 0x4b, 0xe7, 0x24, 0x56, 0x55, 0x2a, 0xa4, 0xe4, 0xa7, 0xeb, 0x0c, 0x7f, 0xc5, 0x00, 0xff, 0x0a, 0x65, 0x5f,
};

static void test_deflate(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(256)), *scratch = ek_arena_create(EK_MB(64));
  if (!a || !scratch) return;
  sp_mem_slice_t out;
  CHECK(ek_inflate(a, (sp_mem_slice_t){ (u8 *)python_zlib, sizeof(python_zlib) }, EK_DEFLATE_ZLIB, 0, &out) == EK_OK);
  CHECK(out.len == 281 && sp_mem_is_equal(out.data, "ek engine: the quick brown fox", 30));

  // Round trips: every level and format, over text-like, random and run-heavy data.
  u32 n = 200000;
  u8 *data = ek_arena_push(a, n, 16);
  ek_rng_t rng = ek_rng_seed(3, 0);
  for (u32 i = 0; i < n; i++) {
    u32 part = i / 50000u;
    data[i] = part == 0 ? (u8)"etaoin shrdlu"[ek_rng_below(&rng, 13)] : part == 1 ? (u8)ek_rng_u32(&rng)
            : part == 2 ? (u8)(i / 997u) : (u8)(i % 7u);
  }
  bool trips = true, smaller = true;
  for (u32 fmt = 0; fmt < 3; fmt++) {
    for (u32 level = 0; level <= 9; level++) {
      sp_mem_slice_t packed = ek_deflate(a, scratch, (sp_mem_slice_t){ data, n }, (ek_deflate_format_t)fmt, level);
      trips &= ek_inflate(a, packed, (ek_deflate_format_t)fmt, 0, &out) == EK_OK && out.len == n &&
               sp_mem_is_equal(out.data, data, n);
      if (level) smaller &= packed.len < n * 3u / 4u;
    }
  }
  CHECK(trips && smaller);
  sp_mem_slice_t empty = ek_deflate(a, scratch, (sp_mem_slice_t){0}, EK_DEFLATE_GZIP, 6);
  CHECK(ek_inflate(a, empty, EK_DEFLATE_GZIP, 0, &out) == EK_OK && out.len == 0);

  // Damage: every truncation and a flipped bit in each byte are errors, never crashes.
  sp_mem_slice_t packed = ek_deflate(a, scratch, (sp_mem_slice_t){ data, 20000 }, EK_DEFLATE_ZLIB, 6);
  bool caught = true;
  for (u64 cut = 0; cut < packed.len; cut += 1 + cut / 16) {
    caught &= ek_inflate(a, (sp_mem_slice_t){ packed.data, cut }, EK_DEFLATE_ZLIB, 0, &out) != EK_OK;
  }
  // Bit flips: zlib's Adler-32 is weak (a flip can reshuffle a few output bytes
  // into the same sums: about one in 1600 here), gzip's CRC-32 is not. Flips in
  // gzip's unchecked header fields (time, flags for absent fields, OS) are skipped.
  u32 missed[2] = {0}, flips[2] = {0};
  for (u32 f = 0; f < 2; f++) {
    ek_deflate_format_t fmt = f ? EK_DEFLATE_GZIP : EK_DEFLATE_ZLIB;
    sp_mem_slice_t p = ek_deflate(a, scratch, (sp_mem_slice_t){ data, 20000 }, fmt, 6);
    u8 *bad = ek_arena_push(a, p.len, 16);
    for (u64 i = f ? 10u : 0u; i < p.len; i += 7) {
      EK_MEM_COPY(bad, p.data, p.len);
      bad[i] ^= (u8)(1u << (i % 8u));
      flips[f]++;
      missed[f] += ek_inflate(a, (sp_mem_slice_t){ bad, p.len }, fmt, 0, &out) == EK_OK;
    }
  }
  CHECK(caught && missed[0] <= flips[0] / 500u && missed[1] == 0);
  // A bomb: 10 MB of zeros packs to about 10 KB; a 1 MB limit stops it.
  u8 *zeros = ek_arena_push(a, 10000000, 16);
  sp_mem_slice_t bomb = ek_deflate(a, scratch, (sp_mem_slice_t){ zeros, 10000000 }, EK_DEFLATE_RAW, 9);
  CHECK(bomb.len < 20000 && ek_inflate(a, bomb, EK_DEFLATE_RAW, EK_MB(1), &out) == EK_ERR_INVALID_DATA);
  u8 tiny_out[16];
  u64 written = 0;
  CHECK(ek_inflate_into(tiny_out, sizeof(tiny_out), bomb, EK_DEFLATE_RAW, &written) == EK_ERR_INVALID_DATA);
  ek_arena_destroy(scratch);
  ek_arena_destroy(a);
}

static void test_window_caps(u32 *failures) {
  ek_window_desc_t desc = { .centered = true, .transparent = true, .always_on_top = true };
  u32 all = EK_WINDOW_CAP_POSITION | EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT | EK_WINDOW_CAP_ALWAYS_ON_TOP;
  CHECK(ek_window_unsupported(&desc, all) == 0);
  // Wayland-like: no positions, no always-on-top.
  u32 wayland = EK_WINDOW_CAP_UNDECORATED | EK_WINDOW_CAP_TRANSPARENT;
  CHECK(ek_window_unsupported(&desc, wayland) == (EK_WINDOW_CAP_POSITION | EK_WINDOW_CAP_ALWAYS_ON_TOP));
  desc = (ek_window_desc_t){ .positioned = true, .undecorated = true };
  CHECK(ek_window_unsupported(&desc, 0) == (EK_WINDOW_CAP_POSITION | EK_WINDOW_CAP_UNDECORATED));
  desc = (ek_window_desc_t){0};
  CHECK(ek_window_unsupported(&desc, 0) == 0); // defaults never warn
}

// Our sin/cos against libm's (tests run natively, where the builtins are libm).
static void test_trig(u32 *failures) {
  f64 worst = 0.0;
  for (s32 i = -200000; i <= 200000; i++) {
    f32 x = (f32)i * 0.0005f; // -100 .. 100 radians
    f64 ds = (f64)ek_sinf(x) - (f64)__builtin_sinf(x);
    f64 dc = (f64)ek_cosf(x) - (f64)__builtin_cosf(x);
    worst = EK_MAX(worst, EK_MAX(ds < 0 ? -ds : ds, dc < 0 ? -dc : dc));
  }
  CHECK(worst < 1e-6);
  if (worst >= 1e-6) EK_LOG(EK_LOG_ERROR, "test", "trig worst error {}", sp_fmt_float(worst));
}

// Big skewed sorts on one thread: buckets too big for cache split again,
// equal digits skip their passes. Half the keys equal, a quarter in a narrow
// band, the rest anywhere.
static void test_sort_big(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  const u64 n = 300000;
  u64 *keys = EK_PUSH_ARRAY(arena, u64, n), *tmp = EK_PUSH_ARRAY(arena, u64, n);
  u32 *values = EK_PUSH_ARRAY(arena, u32, n), *tmp_values = EK_PUSH_ARRAY(arena, u32, n);
  for (u32 packed = 0; packed < 2; packed++) {
    u64 o = 0, a = ~(u64)0;
    for (u64 i = 0; i < n; i++) {
      u32 r = ek_hash_rand(11, i);
      u64 key = r % 2u ? 0x5A5A0000ull : r % 4u ? 0x5A5A0000ull + (ek_hash_rand(12, i) & 0xFFu) : ek_hash_rand(13, i);
      keys[i] = packed ? key << 32 | i : key;
      values[i] = (u32)i;
      o |= key;
      a &= key;
    }
    u32 lo, hi;
    ek_sort_bits(o, a, &lo, &hi);
    if (packed) ek_sort_u64(keys, NULL, tmp, NULL, n, 32u + lo, 32u + hi);
    else ek_sort_u64(keys, values, tmp, tmp_values, n, lo, hi);
    u32 wrong = 0;
    for (u64 i = 1; i < n; i++) {
      u64 k0 = packed ? keys[i - 1] >> 32 : keys[i - 1], k1 = packed ? keys[i] >> 32 : keys[i];
      u64 v0 = packed ? (u32)keys[i - 1] : values[i - 1], v1 = packed ? (u32)keys[i] : values[i];
      if (k0 > k1 || (k0 == k1 && v0 >= v1)) wrong++;
    }
    CHECK(wrong == 0);
  }
  ek_arena_destroy(arena);
}

// Keys holding small numbers in a field (the renderer's groups): with ek_sort_count_or's bound, sorting orders them
// for every count. The largest number alone as the bound (2, for 0 1 2) left groups 0 and 1 tied in call order.
// ek/net: addresses, messages over a byte stream, join codes.
static bool net_addr_round(const c8 *text, bool port, const c8 *want) {
  ek_net_addr_t a;
  c8 out[EK_NET_ADDR_TEXT];
  if (!ek_net_addr_parse(sp_cstr_as_str(text), &a)) return false;
  ek_net_addr_format(&a, port, out);
  return sp_cstr_equal(out, want);
}

static void test_net(u32 *failures) {
  ek_net_addr_t a;
  CHECK(net_addr_round("192.168.1.20", false, "192.168.1.20"));
  CHECK(net_addr_round("10.0.0.1:27015", true, "10.0.0.1:27015"));
  CHECK(net_addr_round("::1", false, "::1"));
  CHECK(net_addr_round("2001:0db8:0000:0000:0000:ff00:0042:8329", false, "2001:db8::ff00:42:8329"));
  CHECK(net_addr_round("[fe80::1:2]:443", true, "[fe80::1:2]:443"));
  CHECK(net_addr_round("1:0:0:2:0:0:0:3", false, "1:0:0:2::3")); // the longest run of zeros
  CHECK(net_addr_round("::ffff:1.2.3.4", false, "::ffff:102:304"));
  CHECK(!ek_net_addr_parse(sp_str_lit("256.1.1.1"), &a) && !ek_net_addr_parse(sp_str_lit("1.2.3"), &a));
  CHECK(!ek_net_addr_parse(sp_str_lit("1::2::3"), &a) && !ek_net_addr_parse(sp_str_lit("1.2.3.4:70000"), &a));
  CHECK(!ek_net_addr_parse(sp_str_lit("1:2:3:4:5:6:7:8:9"), &a) && !ek_net_addr_parse(sp_str_lit("hello"), &a));
  const struct { const c8 *text; ek_net_addr_kind_t kind; } kinds[] = {
    { "127.0.0.1", EK_NET_ADDR_LOOPBACK }, { "10.1.2.3", EK_NET_ADDR_PRIVATE }, { "172.31.0.1", EK_NET_ADDR_PRIVATE },
    { "172.32.0.1", EK_NET_ADDR_GLOBAL }, { "192.168.0.9", EK_NET_ADDR_PRIVATE }, { "100.64.0.1", EK_NET_ADDR_SHARED },
    { "100.127.255.255", EK_NET_ADDR_SHARED }, { "100.128.0.1", EK_NET_ADDR_GLOBAL }, { "169.254.3.3", EK_NET_ADDR_LINK_LOCAL },
    { "8.8.8.8", EK_NET_ADDR_GLOBAL }, { "224.0.0.251", EK_NET_ADDR_OTHER }, { "203.0.113.5", EK_NET_ADDR_OTHER },
    { "::1", EK_NET_ADDR_LOOPBACK }, { "fd12::1", EK_NET_ADDR_PRIVATE }, { "fe80::1", EK_NET_ADDR_LINK_LOCAL },
    { "2a02:1::1", EK_NET_ADDR_GLOBAL }, { "2001:db8::1", EK_NET_ADDR_OTHER }, { "ff02::1", EK_NET_ADDR_OTHER },
  };
  u32 wrong = 0;
  for (u32 i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
    wrong += !ek_net_addr_parse(sp_cstr_as_str(kinds[i].text), &a) || ek_net_addr_kind(&a) != kinds[i].kind;
  }
  CHECK(wrong == 0);

  // Messages arrive whole however the bytes are cut: here one byte at a time, then all at once.
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  ek_net_stream_t *from = EK_PUSH(arena, ek_net_stream_t), *to = EK_PUSH(arena, ek_net_stream_t);
  u8 msg[300], got[EK_NET_MESSAGE_MAX];
  for (u32 i = 0; i < sizeof msg; i++) msg[i] = (u8)(i * 7u);
  CHECK(ek_net_stream_put(from, msg, 1) && ek_net_stream_put(from, msg, 300) && ek_net_stream_put(from, msg, 2));
  CHECK(!ek_net_stream_put(from, msg, 0) && !ek_net_stream_put(from, got, EK_NET_MESSAGE_MAX + 1u));
  const u8 *bytes;
  u32 pending = ek_net_stream_outgoing(from, &bytes), taken = 0;
  s32 lens[3] = {0};
  CHECK(pending == 2u + 1u + 2u + 300u + 2u + 2u);
  for (u32 i = 0; i < pending; i++) {
    u8 *space;
    if (ek_net_stream_room(to, &space) == 0) break;
    space[0] = bytes[i];
    ek_net_stream_got(to, 1);
    s32 n = ek_net_stream_take(to, got, sizeof got);
    if (n > 0 && taken < 3) {
      lens[taken] = n;
      wrong += !EK_MEM_EQ(got, msg, (u32)n);
      taken++;
    }
  }
  ek_net_stream_sent(from, pending);
  CHECK(taken == 3 && lens[0] == 1 && lens[1] == 300 && lens[2] == 2 && wrong == 0);
  CHECK(ek_net_stream_outgoing(from, &bytes) == 0 && ek_net_stream_take(to, got, sizeof got) == 0);
  u32 queued = 0; // the queue fills, then takes more as it is sent
  while (ek_net_stream_put(from, got, 4000)) queued++;
  ek_net_stream_sent(from, 4002u);
  CHECK(queued == EK_NET_STREAM_OUT / 4002u && ek_net_stream_put(from, got, 4000));
  // A stranger's bytes (an HTTP request) are no message: the stream is broken, and stays so.
  ek_net_stream_t *junk = EK_PUSH(arena, ek_net_stream_t);
  u8 *space;
  ek_net_stream_room(junk, &space);
  EK_MEM_COPY(space, "GET / HTTP/1.1\r\n", 16);
  ek_net_stream_got(junk, 16);
  CHECK(ek_net_stream_take(junk, got, sizeof got) == -1 && ek_net_stream_take(junk, got, sizeof got) == -1);

  // Codes: what is written reads back; typos and strangers' text are told apart.
  ek_net_code_t code = { .count = 2, .secret = 0xC0FFEE42u }, back;
  ek_net_addr_parse(sp_str_lit("192.168.1.20:27015"), &code.addrs[0]);
  ek_net_addr_parse(sp_str_lit("203.0.113.9:27015"), &code.addrs[1]);
  c8 text[EK_NET_CODE_TEXT];
  u32 len = ek_net_code_write(&code, text);
  CHECK(len > 0 && len <= 32);
  CHECK(ek_net_code_read(sp_cstr_as_str(text), &back) == EK_NET_CODE_OK && back.count == 2 && back.secret == code.secret &&
        ek_net_addr_equal(&back.addrs[0], &code.addrs[0]) && ek_net_addr_equal(&back.addrs[1], &code.addrs[1]));
  code.count = 1;
  len = ek_net_code_write(&code, text);
  CHECK(len <= 24); // IPv4 alone: about 20 characters
  c8 lower[EK_NET_CODE_TEXT]; // pasted in lower case, with spaces, 0 and 1 typed as o and l
  for (u32 i = 0; i <= len; i++) {
    c8 c = text[i];
    lower[i] = c == '0' ? 'o' : c == '1' ? 'l' : c == '-' ? ' ' : (c >= 'A' && c <= 'Z') ? (c8)(c - 'A' + 'a') : c;
  }
  CHECK(ek_net_code_read(sp_cstr_as_str(lower), &back) == EK_NET_CODE_OK && back.secret == code.secret);
  u32 caught = 0, changes = 0; // every single-character change is caught (a check of 5 bits misses 1 in 32 at worst)
  for (u32 i = 0; i < len; i++) {
    if (text[i] == '-') continue;
    c8 keep = text[i];
    for (u32 v = 0; v < 32; v++) {
      c8 c = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"[v];
      if (c == keep) continue;
      text[i] = c;
      ek_net_code_err_t err = ek_net_code_read(sp_cstr_as_str(text), &back);
      caught += err != EK_NET_CODE_OK || back.secret != code.secret || !ek_net_addr_equal(&back.addrs[0], &code.addrs[0]) ? 1u : 0u;
      changes++;
    }
    text[i] = keep;
  }
  CHECK(caught * 32u >= changes * 31u);
  CHECK(ek_net_code_read(sp_str_lit(""), &back) == EK_NET_CODE_EMPTY);
  CHECK(ek_net_code_read(sp_str_lit("https://example.com"), &back) == EK_NET_CODE_BAD);
  CHECK(ek_net_code_read(sp_str_lit("ABCD-EFGH-U"), &back) == EK_NET_CODE_BAD);
  code = (ek_net_code_t){ .count = 3, .secret = 7 }; // IPv6 and a port per address
  ek_net_addr_parse(sp_str_lit("192.168.1.20:1"), &code.addrs[0]);
  ek_net_addr_parse(sp_str_lit("[2a02:1:2:3:4:5:6:7]:2"), &code.addrs[1]);
  ek_net_addr_parse(sp_str_lit("8.8.4.4:3"), &code.addrs[2]);
  len = ek_net_code_write(&code, text);
  CHECK(ek_net_code_read(sp_cstr_as_str(text), &back) == EK_NET_CODE_OK && back.count == 3 &&
        ek_net_addr_equal(&back.addrs[1], &code.addrs[1]) && back.addrs[2].port == 3);
  ek_arena_destroy(arena);
}

static void test_sort_count_or(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  u64 *keys = EK_PUSH_ARRAY(arena, u64, 256), *tmp = EK_PUSH_ARRAY(arena, u64, 256);
  u32 wrong = 0;
  for (u32 count = 1; count <= 64; count++) {
    for (u32 depth_bits = 0; depth_bits <= 8; depth_bits += 8) {
      u64 n = (u64)count * 4u;
      for (u64 i = 0; i < n; i++) keys[i] = ((u64)(count - 1u - i % count) << depth_bits) << 32 | i; // highest first
      u32 lo, hi;
      ek_sort_bits(ek_sort_count_or(count) << depth_bits, 0, &lo, &hi);
      if (lo != hi) ek_sort_u64(keys, NULL, tmp, NULL, n, 32u + lo, 32u + hi);
      for (u64 i = 1; i < n; i++) wrong += (keys[i - 1] >> 32) > (keys[i] >> 32);
    }
    wrong += (ek_sort_count_or(count) & (count - 1u)) != count - 1u; // covers the largest
  }
  CHECK(wrong == 0);
  CHECK(ek_sort_count_or(0) == 0 && ek_sort_count_or(1) == 0 && ek_sort_count_or(3) == 3 && ek_sort_count_or(5) == 7);
  ek_arena_destroy(arena);
}

// The 2D camera: to_world undoes to_screen, and the matrix agrees with to_screen.
static void test_camera(u32 *failures) {
  const ek_camera2d_t cams[] = {
    { .zoom = 1.0f },
    { .offset = { 160, 90 }, .target = { 300, 200 }, .zoom = 2.0f },
    { .offset = { 640, 360 }, .target = { -50, 75 }, .rotation = 33.0f, .zoom = 0.5f },
    { .offset = { 10, 20 }, .target = { 5, 5 }, .rotation = -170.0f }, // zoom 0 means 1
  };
  u32 wrong = 0;
  for (u32 c = 0; c < EK_ARRAY_COUNT(cams); c++) {
    for (u32 i = 0; i < 64; i++) {
      ek_vec2_t w = { (ek_hash_rand_f32(5, i) - 0.5f) * 2000.0f, (ek_hash_rand_f32(6, i) - 0.5f) * 2000.0f };
      ek_vec2_t s = ek_camera2d_to_screen(&cams[c], w);
      ek_vec2_t back = ek_camera2d_to_world(&cams[c], s);
      if (ek_absf(back.x - w.x) > 0.01f || ek_absf(back.y - w.y) > 0.01f) wrong++;
    }
    // The target lands on the offset.
    ek_vec2_t t = ek_camera2d_to_screen(&cams[c], cams[c].target);
    if (ek_absf(t.x - cams[c].offset.x) > 0.001f || ek_absf(t.y - cams[c].offset.y) > 0.001f) wrong++;
  }
  CHECK(wrong == 0);
  // Zoom 2 doubles distances from the target; rotation 90 turns +x into +y (y down: clockwise).
  ek_camera2d_t z = { .zoom = 2.0f };
  ek_vec2_t p = ek_camera2d_to_screen(&z, (ek_vec2_t){ 3, 4 });
  CHECK(p.x == 6.0f && p.y == 8.0f);
  ek_camera2d_t r = { .rotation = 90.0f, .zoom = 1.0f };
  ek_vec2_t q = ek_camera2d_to_screen(&r, (ek_vec2_t){ 1, 0 });
  CHECK(ek_absf(q.x) < 1e-5f && ek_absf(q.y - 1.0f) < 1e-5f);
}

static bool near3(ek_vec3_t a, ek_vec3_t b, f32 eps) {
  return ek_absf(a.x - b.x) <= eps && ek_absf(a.y - b.y) <= eps && ek_absf(a.z - b.z) <= eps;
}

static bool near_mat4(ek_mat4_t a, ek_mat4_t b, f32 eps) {
  for (u32 c = 0; c < 4; c++) {
    for (u32 r = 0; r < 4; r++) {
      if (ek_absf(a.m[c][r] - b.m[c][r]) > eps) return false;
    }
  }
  return true;
}

// The same rotation (q and -q are).
static bool near_quat(ek_quat_t a, ek_quat_t b, f32 eps) {
  return ek_absf(ek_absf(ek_quat_dot(a, b)) - 1.0f) <= eps;
}

static ek_vec3_t rand3(u32 seed, u32 i, f32 range) {
  return (ek_vec3_t){ (ek_hash_rand_f32(seed, i * 3u) - 0.5f) * 2.0f * range,
                      (ek_hash_rand_f32(seed, i * 3u + 1u) - 0.5f) * 2.0f * range,
                      (ek_hash_rand_f32(seed, i * 3u + 2u) - 0.5f) * 2.0f * range };
}

static ek_quat_t rand_quat(u32 seed, u32 i) {
  ek_vec3_t axis = rand3(seed, i, 1.0f);
  if (ek_vec3_length_sq(axis) < 1e-4f) axis = (ek_vec3_t){ 0, 1, 0 };
  return ek_quat_from_axis_angle(axis, (ek_hash_rand_f32(seed + 1u, i) - 0.5f) * 4.0f * EK_PI);
}

static void test_math_scalar(u32 *failures) {
  f64 worst_tan = 0.0, worst_asin = 0.0, worst_atan = 0.0, worst_atan2 = 0.0;
  for (s32 i = -20000; i <= 20000; i++) {
    f32 x = (f32)i * 0.0000785f; // -1.57 .. 1.57
    f64 t = (f64)__builtin_tanf(x), dt = (f64)ek_tanf(x) - t;
    worst_tan = EK_MAX(worst_tan, (dt < 0 ? -dt : dt) / (t < 0 ? -t : t > 1.0 ? t : 1.0));
    f32 u = (f32)i / 20000.0f; // -1 .. 1
    f64 da = (f64)ek_asinf(u) - (f64)__builtin_asinf(u);
    worst_asin = EK_MAX(worst_asin, da < 0 ? -da : da);
    f32 w = (f32)i * 0.005f; // -100 .. 100
    f64 dn = (f64)ek_atanf(w) - (f64)__builtin_atanf(w);
    worst_atan = EK_MAX(worst_atan, dn < 0 ? -dn : dn);
  }
  for (u32 i = 0; i < 20000; i++) {
    f32 y = (ek_hash_rand_f32(41, i) - 0.5f) * 200.0f, x = (ek_hash_rand_f32(42, i) - 0.5f) * 200.0f;
    if (i % 7 == 0) x = 0.0f;
    if (i % 11 == 0) y = 0.0f;
    f64 d = (f64)ek_atan2f(y, x) - (f64)__builtin_atan2f(y, x);
    if (x == 0.0f && y == 0.0f) d = (f64)ek_atan2f(y, x);
    worst_atan2 = EK_MAX(worst_atan2, d < 0 ? -d : d);
  }
  CHECK(worst_tan < 2e-6);
  CHECK(worst_asin < 1e-6);
  CHECK(worst_atan < 1e-6);
  CHECK(worst_atan2 < 1e-6);
  // Small angles keep their precision (the acos-based atan2 lost it).
  CHECK(ek_absf(ek_atan2f(1e-3f, 1.0f) - 9.9999967e-4f) < 1e-9f);
  if (worst_tan >= 2e-6 || worst_asin >= 1e-6 || worst_atan >= 1e-6 || worst_atan2 >= 1e-6) {
    EK_LOG(EK_LOG_ERROR, "test", "tan {} asin {} atan {} atan2 {}", sp_fmt_float(worst_tan), sp_fmt_float(worst_asin),
           sp_fmt_float(worst_atan), sp_fmt_float(worst_atan2));
  }
}

static void test_math_matrices(u32 *failures) {
  u32 wrong_inverse = 0, wrong_affine = 0, wrong_mat3 = 0, wrong_normal = 0;
  for (u32 i = 0; i < 200; i++) {
    // Random, well conditioned: a rotation, scale and translation, then a
    // projective last row for the general inverse.
    ek_transform_t t = { rand3(10, i, 50.0f), rand_quat(11, i),
                         ek_vec3_add((ek_vec3_t){ 0.5f, 0.5f, 0.5f }, ek_vec3_abs(rand3(12, i, 2.0f))) };
    ek_mat4_t affine = ek_transform_to_mat4(t);
    ek_mat4_t general = affine;
    general.m[0][3] = (ek_hash_rand_f32(13, i) - 0.5f) * 0.1f;
    general.m[2][3] = (ek_hash_rand_f32(14, i) - 0.5f) * 0.1f;
    if (!near_mat4(ek_mat4_mul(general, ek_mat4_invert(general)), EK_MAT4_IDENTITY, 1e-3f)) wrong_inverse++;
    if (!near_mat4(ek_mat4_mul(ek_mat4_invert(affine), affine), EK_MAT4_IDENTITY, 1e-4f)) wrong_inverse++;
    if (!near_mat4(ek_mat4_invert_affine(affine), ek_mat4_invert(affine), 1e-4f)) wrong_affine++;
    ek_mat3_t l = ek_mat3_from_mat4(affine);
    ek_mat3_t li = ek_mat3_mul(l, ek_mat3_invert(l));
    if (!near_mat4(ek_mat4_from_mat3(li), EK_MAT4_IDENTITY, 1e-4f)) wrong_mat3++;
    // Normals stay perpendicular to transformed tangents under non-uniform scale.
    ek_vec3_t n = ek_vec3_normalize(rand3(15, i, 1.0f)), tangent = ek_vec3_perpendicular(n);
    ek_vec3_t n2 = ek_mat3_mul_vec3(ek_mat3_normal(affine), n), t2 = ek_mat4_transform_dir(affine, tangent);
    if (ek_absf(ek_vec3_dot(ek_vec3_normalize(n2), ek_vec3_normalize(t2))) > 1e-4f) wrong_normal++;
    if (ek_absf(ek_vec3_dot(n, tangent)) > 1e-5f || ek_absf(ek_vec3_length(tangent) - 1.0f) > 1e-5f) wrong_normal++;
  }
  CHECK(wrong_inverse == 0);
  CHECK(wrong_affine == 0);
  CHECK(wrong_mat3 == 0);
  CHECK(wrong_normal == 0);
  // Singular: the identity back.
  CHECK(near_mat4(ek_mat4_invert((ek_mat4_t){ 0 }), EK_MAT4_IDENTITY, 0.0f));
  CHECK(ek_absf(ek_mat4_determinant(ek_mat4_scale((ek_vec3_t){ 2, 3, 4 })) - 24.0f) < 1e-5f);

  // A * B applies B first.
  ek_mat4_t tr = ek_mat4_translate((ek_vec3_t){ 10, 0, 0 }), sc = ek_mat4_scale((ek_vec3_t){ 2, 2, 2 });
  CHECK(near3(ek_mat4_transform_point(ek_mat4_mul(tr, sc), (ek_vec3_t){ 1, 1, 1 }), (ek_vec3_t){ 12, 2, 2 }, 0.0f));
  CHECK(near3(ek_mat4_transform_dir(tr, (ek_vec3_t){ 1, 2, 3 }), (ek_vec3_t){ 1, 2, 3 }, 0.0f));
  // Counter-clockwise about +Z: +X to +Y; about +Y: +Z to +X (right-handed).
  CHECK(near3(ek_mat4_transform_dir(ek_mat4_rotate((ek_vec3_t){ 0, 0, 1 }, 0.5f * EK_PI), (ek_vec3_t){ 1, 0, 0 }),
              (ek_vec3_t){ 0, 1, 0 }, 1e-6f));
  CHECK(near3(ek_mat4_transform_dir(ek_mat4_rotate((ek_vec3_t){ 0, 1, 0 }, 0.5f * EK_PI), (ek_vec3_t){ 0, 0, 1 }),
              (ek_vec3_t){ 1, 0, 0 }, 1e-6f));
  CHECK(near3(ek_vec3_cross((ek_vec3_t){ 1, 0, 0 }, (ek_vec3_t){ 0, 1, 0 }), (ek_vec3_t){ 0, 0, 1 }, 0.0f));

  // look_at: the eye goes to the origin, the target down -Z, up stays up.
  ek_vec3_t eye = { 3, 4, 5 }, target = { -1, 0, 2 };
  ek_mat4_t view = ek_mat4_look_at(eye, target, (ek_vec3_t){ 0, 1, 0 });
  CHECK(near3(ek_mat4_transform_point(view, eye), (ek_vec3_t){ 0, 0, 0 }, 1e-5f));
  ek_vec3_t tv = ek_mat4_transform_point(view, target);
  CHECK(ek_absf(tv.x) < 1e-5f && ek_absf(tv.y) < 1e-5f && ek_absf(tv.z + ek_vec3_distance(eye, target)) < 1e-5f);
  CHECK(ek_mat4_transform_point(view, ek_vec3_add(eye, (ek_vec3_t){ 0, 1, 0 })).y > 0.0f);

  // Reverse-Z: near to depth 1, far to 0, nearer is greater.
  ek_mat4_t proj = ek_mat4_perspective(ek_radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
  CHECK(ek_absf(ek_mat4_project_point(proj, (ek_vec3_t){ 0, 0, -0.1f }).z - 1.0f) < 1e-5f);
  CHECK(ek_absf(ek_mat4_project_point(proj, (ek_vec3_t){ 0, 0, -100.0f }).z) < 1e-5f);
  CHECK(ek_mat4_project_point(proj, (ek_vec3_t){ 0, 0, -1.0f }).z > ek_mat4_project_point(proj, (ek_vec3_t){ 0, 0, -2.0f }).z);
  // The top edge of the field of view lands on y = 1.
  CHECK(ek_absf(ek_mat4_project_point(proj, (ek_vec3_t){ 0, ek_tanf(ek_radians(30.0f)) * 5.0f, -5.0f }).y - 1.0f) < 1e-5f);
  ek_mat4_t inf = ek_mat4_perspective_infinite(ek_radians(60.0f), 1.0f, 0.1f);
  CHECK(ek_absf(ek_mat4_project_point(inf, (ek_vec3_t){ 0, 0, -0.1f }).z - 1.0f) < 1e-6f);
  CHECK(ek_mat4_project_point(inf, (ek_vec3_t){ 0, 0, -1e6f }).z < 1e-6f);
  ek_mat4_t ortho = ek_mat4_ortho(-2, 2, -1, 1, 1, 11);
  CHECK(near3(ek_mat4_project_point(ortho, (ek_vec3_t){ 2, 1, -1 }), (ek_vec3_t){ 1, 1, 1 }, 1e-6f));
  CHECK(near3(ek_mat4_project_point(ortho, (ek_vec3_t){ -2, -1, -11 }), (ek_vec3_t){ -1, -1, 0 }, 1e-6f));
}

static void test_math_quat(u32 *failures) {
  u32 wrong_rotate = 0, wrong_matrix = 0, wrong_euler = 0, wrong_slerp = 0, wrong_from_to = 0, wrong_transform = 0;
  for (u32 i = 0; i < 500; i++) {
    ek_vec3_t axis = rand3(20, i, 1.0f);
    if (ek_vec3_length_sq(axis) < 1e-4f) continue;
    f32 angle = (ek_hash_rand_f32(21, i) - 0.5f) * 4.0f * EK_PI;
    ek_quat_t q = ek_quat_from_axis_angle(axis, angle);
    ek_vec3_t v = rand3(22, i, 10.0f);
    ek_vec3_t by_matrix = ek_mat4_transform_dir(ek_mat4_rotate(axis, angle), v);
    if (!near3(ek_quat_rotate(q, v), by_matrix, 1e-4f)) wrong_rotate++;
    if (!near3(ek_mat4_transform_dir(ek_quat_to_mat4(q), v), by_matrix, 1e-4f)) wrong_rotate++;
    if (!near_quat(ek_quat_from_mat3(ek_quat_to_mat3(q)), q, 1e-5f)) wrong_matrix++;
    // q * p rotates by p first.
    ek_quat_t p = rand_quat(23, i);
    if (!near3(ek_quat_rotate(ek_quat_mul(q, p), v), ek_quat_rotate(q, ek_quat_rotate(p, v)), 1e-4f)) wrong_rotate++;
    if (!near3(ek_quat_rotate(ek_quat_conjugate(q), ek_quat_rotate(q, v)), v, 1e-4f)) wrong_rotate++;
    // Euler round trip away from gimbal lock.
    ek_vec3_t e = { (ek_hash_rand_f32(24, i) - 0.5f) * 0.98f * EK_PI, (ek_hash_rand_f32(25, i) - 0.5f) * 1.98f * EK_PI,
                    (ek_hash_rand_f32(26, i) - 0.5f) * 1.98f * EK_PI };
    ek_vec3_t e2 = ek_quat_to_euler(ek_quat_from_euler(e));
    if (!near3(e, e2, 1e-3f) || !near_quat(ek_quat_from_euler(e2), ek_quat_from_euler(e), 1e-5f)) wrong_euler++;
    // Slerp: endpoints, and the halfway rotation is half the angle.
    ek_quat_t a = rand_quat(27, i), b = rand_quat(28, i);
    if (!near_quat(ek_quat_slerp(a, b, 0.0f), a, 1e-5f) || !near_quat(ek_quat_slerp(a, b, 1.0f), b, 1e-5f)) wrong_slerp++;
    ek_quat_t mid = ek_quat_slerp(a, b, 0.5f);
    f32 whole = ek_acosf(ek_absf(ek_quat_dot(a, b))), half = ek_acosf(ek_absf(ek_quat_dot(a, mid)));
    if (ek_absf(whole - 2.0f * half) > 2e-3f) wrong_slerp++;
    // from_to and look_rotation.
    ek_vec3_t from = ek_vec3_normalize(rand3(29, i, 1.0f)), to = ek_vec3_normalize(rand3(30, i, 1.0f));
    if (!near3(ek_quat_rotate(ek_quat_from_to(from, to), from), to, 1e-4f)) wrong_from_to++;
    ek_quat_t look = ek_quat_look_rotation(to, (ek_vec3_t){ 0, 1, 0 });
    if (!near3(ek_quat_rotate(look, (ek_vec3_t){ 0, 0, -1 }), to, 1e-4f)) wrong_from_to++;
    if (ek_quat_rotate(look, (ek_vec3_t){ 1, 0, 0 }).y > 1e-4f || ek_quat_rotate(look, (ek_vec3_t){ 1, 0, 0 }).y < -1e-4f)
      wrong_from_to++; // no roll: right stays horizontal
    // Transforms through matrices and back.
    ek_transform_t t = { rand3(31, i, 20.0f), q, ek_vec3_add((ek_vec3_t){ 0.1f, 0.1f, 0.1f }, ek_vec3_abs(rand3(32, i, 3.0f))) };
    ek_transform_t back = ek_transform_from_mat4(ek_transform_to_mat4(t));
    if (!near3(back.translation, t.translation, 1e-4f) || !near3(back.scale, t.scale, 1e-4f) ||
        !near_quat(back.rotation, t.rotation, 1e-4f))
      wrong_transform++;
    ek_transform_t parent = { rand3(33, i, 20.0f), p, { 2.0f, 2.0f, 2.0f } };
    ek_mat4_t composed = ek_transform_to_mat4(ek_transform_then(t, parent));
    if (!near_mat4(composed, ek_mat4_mul(ek_transform_to_mat4(parent), ek_transform_to_mat4(t)), 1e-3f)) wrong_transform++;
  }
  CHECK(wrong_rotate == 0);
  CHECK(wrong_matrix == 0);
  CHECK(wrong_euler == 0);
  CHECK(wrong_slerp == 0);
  CHECK(wrong_from_to == 0);
  CHECK(wrong_transform == 0);
  // Opposite vectors: half a turn.
  CHECK(near3(ek_quat_rotate(ek_quat_from_to((ek_vec3_t){ 0, 0, 1 }, (ek_vec3_t){ 0, 0, -1 }), (ek_vec3_t){ 0, 0, 1 }),
              (ek_vec3_t){ 0, 0, -1 }, 1e-5f));
  // Yaw turns about +Y; gimbal lock keeps the rotation.
  CHECK(near3(ek_quat_rotate(ek_quat_from_euler((ek_vec3_t){ 0, 0.5f * EK_PI, 0 }), (ek_vec3_t){ 0, 0, -1 }),
              (ek_vec3_t){ -1, 0, 0 }, 1e-6f));
  ek_quat_t locked = ek_quat_from_euler((ek_vec3_t){ 0.5f * EK_PI, 0.3f, 0.2f });
  CHECK(near_quat(ek_quat_from_euler(ek_quat_to_euler(locked)), locked, 1e-4f));
  ek_vec3_t axis;
  f32 angle;
  ek_quat_to_axis_angle(ek_quat_from_axis_angle((ek_vec3_t){ 0, 2, 0 }, 1.25f), &axis, &angle);
  CHECK(near3(axis, (ek_vec3_t){ 0, 1, 0 }, 1e-6f) && ek_absf(angle - 1.25f) < 1e-5f);
  CHECK(near_quat(ek_quat_normalize((ek_quat_t){ 0 }), EK_QUAT_IDENTITY, 0.0f));
}

static void test_math_geometry(u32 *failures) {
  ek_mat4_t view = ek_mat4_look_at((ek_vec3_t){ 0, 0, 10 }, (ek_vec3_t){ 0, 0, 0 }, (ek_vec3_t){ 0, 1, 0 });
  ek_mat4_t proj = ek_mat4_perspective(ek_radians(90.0f), 1.0f, 1.0f, 50.0f);
  ek_mat4_t vp = ek_mat4_mul(proj, view);
  ek_frustum_t f = ek_frustum_from_mat4(vp);
  CHECK(ek_frustum_sphere(&f, (ek_vec3_t){ 0, 0, 0 }, 0.5f));
  CHECK(!ek_frustum_sphere(&f, (ek_vec3_t){ 0, 0, 20 }, 0.5f));   // behind the camera
  CHECK(!ek_frustum_sphere(&f, (ek_vec3_t){ 0, 0, -45 }, 0.5f));  // past far
  CHECK(!ek_frustum_sphere(&f, (ek_vec3_t){ 30, 0, 0 }, 1.0f));   // left of a 90 degree view at distance 10
  CHECK(ek_frustum_sphere(&f, (ek_vec3_t){ 10.5f, 0, 0 }, 1.0f)); // touching the right side
  CHECK(ek_frustum_aabb(&f, (ek_aabb_t){ { -1, -1, -1 }, { 1, 1, 1 } }));
  CHECK(!ek_frustum_aabb(&f, (ek_aabb_t){ { -1, 20, -1 }, { 1, 22, 1 } }));
  // Every planes' distance agrees with clip space: a random point is inside
  // all six exactly when its projection is in the clip volume.
  u32 wrong = 0;
  for (u32 i = 0; i < 2000; i++) {
    ek_vec3_t p = rand3(40, i, 60.0f);
    ek_vec4_t c = ek_mat4_mul_vec4(vp, (ek_vec4_t){ p.x, p.y, p.z, 1.0f });
    bool clip = c.w > 0.0f && ek_absf(c.x) <= c.w && ek_absf(c.y) <= c.w && c.z >= 0.0f && c.z <= c.w;
    if (clip != ek_frustum_sphere(&f, p, 0.0f)) wrong++;
  }
  CHECK(wrong == 0);
  ek_frustum_t fi = ek_frustum_from_mat4(ek_mat4_mul(ek_mat4_perspective_infinite(ek_radians(90.0f), 1.0f, 1.0f), view));
  CHECK(ek_frustum_sphere(&fi, (ek_vec3_t){ 0, 0, -1e6f }, 0.5f)); // no far plane

  // Transformed boxes hold their transformed corners.
  ek_aabb_t box = { { -1, -2, -3 }, { 4, 5, 6 } };
  ek_mat4_t m = ek_transform_to_mat4((ek_transform_t){ { 5, -3, 2 }, rand_quat(43, 1), { 1, 2, 0.5f } });
  ek_aabb_t tb = ek_aabb_transform(box, m);
  u32 outside = 0;
  for (u32 k = 0; k < 8; k++) {
    ek_vec3_t corner = { (k & 1) ? box.max.x : box.min.x, (k & 2) ? box.max.y : box.min.y, (k & 4) ? box.max.z : box.min.z };
    ek_vec3_t pc = ek_mat4_transform_point(m, corner);
    ek_aabb_t grown = { ek_vec3_sub(tb.min, (ek_vec3_t){ 1e-4f, 1e-4f, 1e-4f }), ek_vec3_add(tb.max, (ek_vec3_t){ 1e-4f, 1e-4f, 1e-4f }) };
    if (!ek_aabb_contains(grown, pc)) outside++;
  }
  CHECK(outside == 0);

  // Rays.
  ek_ray_t ray = { { 0, 0, 10 }, { 0, 0, -1 } };
  ek_ray_hit_t h = ek_ray_sphere(ray, (ek_vec3_t){ 0, 0, 0 }, 2.0f);
  CHECK(h.hit && ek_absf(h.t - 8.0f) < 1e-5f && near3(h.normal, (ek_vec3_t){ 0, 0, 1 }, 1e-6f));
  h = ek_ray_sphere((ek_ray_t){ { 0, 0, 0 }, { 1, 0, 0 } }, (ek_vec3_t){ 0, 0, 0 }, 2.0f); // from inside
  CHECK(h.hit && ek_absf(h.t - 2.0f) < 1e-5f && near3(h.normal, (ek_vec3_t){ -1, 0, 0 }, 1e-6f));
  CHECK(!ek_ray_sphere(ray, (ek_vec3_t){ 5, 0, 0 }, 2.0f).hit);
  CHECK(!ek_ray_sphere(ray, (ek_vec3_t){ 0, 0, 20 }, 2.0f).hit); // behind
  h = ek_ray_aabb(ray, (ek_aabb_t){ { -1, -1, -1 }, { 1, 1, 1 } });
  CHECK(h.hit && ek_absf(h.t - 9.0f) < 1e-5f && near3(h.normal, (ek_vec3_t){ 0, 0, 1 }, 0.0f));
  h = ek_ray_aabb((ek_ray_t){ { 0, 0, 0 }, { 0, 1, 0 } }, (ek_aabb_t){ { -1, -1, -1 }, { 1, 3, 1 } });
  CHECK(h.hit && ek_absf(h.t - 3.0f) < 1e-5f);
  CHECK(!ek_ray_aabb(ray, (ek_aabb_t){ { 2, -1, -1 }, { 3, 1, 1 } }).hit);
  h = ek_ray_triangle(ray, (ek_vec3_t){ -1, -1, 0 }, (ek_vec3_t){ 1, -1, 0 }, (ek_vec3_t){ 0, 1, 0 });
  CHECK(h.hit && ek_absf(h.t - 10.0f) < 1e-5f && near3(h.normal, (ek_vec3_t){ 0, 0, 1 }, 1e-6f));
  h = ek_ray_triangle(ray, (ek_vec3_t){ -1, -1, 0 }, (ek_vec3_t){ 0, 1, 0 }, (ek_vec3_t){ 1, -1, 0 }); // back face
  CHECK(h.hit && near3(h.normal, (ek_vec3_t){ 0, 0, 1 }, 1e-6f));
  CHECK(!ek_ray_triangle(ray, (ek_vec3_t){ 2, 2, 0 }, (ek_vec3_t){ 3, 2, 0 }, (ek_vec3_t){ 2, 3, 0 }).hit);
  h = ek_ray_plane(ray, ek_plane_from_point((ek_vec3_t){ 0, 0, 1 }, (ek_vec3_t){ 0, 0, 4 }));
  CHECK(h.hit && ek_absf(h.t - 6.0f) < 1e-5f && near3(h.point, (ek_vec3_t){ 0, 0, 4 }, 1e-5f));
  // The ray through the screen's centre is the camera's view direction, and
  // through a corner it passes that corner's frustum edge.
  ek_mat4_t ivp = ek_mat4_invert(vp);
  ek_ray_t centre = ek_ray_from_ndc(ivp, 0.0f, 0.0f);
  CHECK(near3(centre.direction, (ek_vec3_t){ 0, 0, -1 }, 1e-4f) && near3(centre.origin, (ek_vec3_t){ 0, 0, 9 }, 1e-3f));
  ek_ray_t corner = ek_ray_from_ndc(ivp, 1.0f, 1.0f);
  CHECK(near3(corner.direction, ek_vec3_normalize((ek_vec3_t){ 1, 1, -1 }), 1e-4f));
  ek_ray_t ortho_ray = ek_ray_from_ndc(ek_mat4_invert(ek_mat4_mul(ek_mat4_ortho(-5, 5, -5, 5, 0.5f, 30), view)), 0.5f, 0.0f);
  CHECK(near3(ortho_ray.direction, (ek_vec3_t){ 0, 0, -1 }, 1e-4f) && ek_absf(ortho_ray.origin.x - 2.5f) < 1e-4f);
}

// Signed volume (divergence theorem): positive when the triangles face out.
static f64 mesh_volume(const ek_mesh_data_t *m) {
  f64 v = 0.0;
  for (u32 t = 0; t + 2 < m->index_count; t += 3) {
    ek_vec3_t a = m->positions[m->indices[t]], b = m->positions[m->indices[t + 1]], c = m->positions[m->indices[t + 2]];
    v += (f64)ek_vec3_dot(a, ek_vec3_cross(b, c)) / 6.0;
  }
  return v;
}

// Every triangle winds counter-clockwise seen from where its vertices' normals point.
static u32 mesh_wrong_faces(const ek_mesh_data_t *m) {
  u32 wrong = 0;
  for (u32 t = 0; t + 2 < m->index_count; t += 3) {
    u32 i0 = m->indices[t], i1 = m->indices[t + 1], i2 = m->indices[t + 2];
    ek_vec3_t face = ek_vec3_cross(ek_vec3_sub(m->positions[i1], m->positions[i0]), ek_vec3_sub(m->positions[i2], m->positions[i0]));
    ek_vec3_t n = ek_vec3_add(ek_vec3_add(m->normals[i0], m->normals[i1]), m->normals[i2]);
    if (ek_vec3_dot(face, n) <= 0.0f) wrong++;
  }
  return wrong;
}

// Image-based lighting's bake: half floats, the lat-long mapping, and what a
// uniform environment must give back (the same light at every roughness and
// in every direction: the filters keep energy). A sky's sun must not leak
// below the horizon.
static void test_environment(u32 *failures) {
  CHECK(ek_env_half(0.0f) == 0x0000u);
  CHECK(ek_env_half(1.0f) == 0x3C00u);
  CHECK(ek_env_half(-2.0f) == 0xC000u);
  CHECK(ek_env_half(65504.0f) == 0x7BFFu);
  CHECK(ek_env_half(1e9f) == 0x7BFFu);
  CHECK(ek_env_half(0.333333f) == 0x3555u);
  CHECK(ek_env_half(6.1035156e-05f) == 0x0400u); // the smallest normal
  CHECK(ek_env_half(5.9604645e-08f) == 0x0001u); // the smallest subnormal
  CHECK(ek_env_half(3.0517578e-05f) == 0x0200u); // a subnormal
  for (u32 i = 0; i < 64; i++) {
    f32 u = ((f32)i + 0.5f) / 64.0f, v = ((f32)(i * 7u % 64u) + 0.5f) / 64.0f, u2, v2;
    ek_vec3_t d = ek_env_dir(u, v);
    ek_env_uv(d, &u2, &v2);
    CHECK(ek_absf(ek_vec3_length(d) - 1.0f) < 1e-4f);
    CHECK(ek_absf(u2 - u) < 1e-3f && ek_absf(v2 - v) < 1e-3f);
  }
  ek_vec3_t fwd = ek_env_dir(0.5f, 0.5f);
  CHECK(ek_absf(fwd.z + 1.0f) < 1e-4f); // -Z in the middle

  ek_arena_t *a = ek_arena_create(EK_MB(16));
  // A Radiance file: an 8-pixel row run-length coded, then a flat one.
  {
    u8 file[256];
    u32 n = 0;
    const char *head = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 8\n";
    for (const char *c = head; *c; c++) file[n++] = (u8)*c;
    const u8 rle[] = { 2, 2, 0, 8, 136, 128, 8, 0, 16, 32, 48, 64, 80, 96, 112, 136, 64, 136, 129 };
    for (u32 i = 0; i < sizeof(rle); i++) file[n++] = rle[i];
    for (u32 x = 0; x < 8; x++) file[n++] = 128, file[n++] = 64, file[n++] = 32, file[n++] = 130;
    ek_image_hdr_t img;
    CHECK(ek_image_decode_hdr(a, (sp_mem_slice_t){ .data = file, .len = n }, &img) == EK_OK);
    CHECK(img.width == 8 && img.height == 2);
    if (img.rgb) {
      CHECK(img.rgb[0] == 1.0f && img.rgb[1] == 0.0f && img.rgb[2] == 0.5f);
      CHECK(img.rgb[7 * 3 + 1] == 112.0f / 128.0f);
      CHECK(img.rgb[8 * 3] == 2.0f && img.rgb[8 * 3 + 1] == 1.0f && img.rgb[8 * 3 + 2] == 0.5f);
    }
    ek_image_hdr_t bad;
    CHECK(ek_image_decode_hdr(a, (sp_mem_slice_t){ .data = file, .len = n - 5u }, &bad) == EK_ERR_INVALID_DATA);
    CHECK(ek_image_decode_hdr(a, (sp_mem_slice_t){ .data = (u8 *)"#?RADIANCE\n", .len = 11 }, &bad) == EK_ERR_INVALID_DATA);
  }
  ek_env_t env;
  ek_env_init(&env, a, 64);
  CHECK(env.width == 64 && env.height == 32 && env.levels == 3);
  ek_env_sky_t grey = { .zenith = { 0.5f, 0.25f, 1.0f }, .horizon = { 0.5f, 0.25f, 1.0f }, .ground = { 0.5f, 0.25f, 1.0f } };
  ek_env_fill_sky(&env, &grey, 0, 10);
  ek_env_fill_sky(&env, &grey, 10, env.height); // in pieces, as lanes would
  ek_env_source_mips(&env);
  for (u32 k = 1; k < env.levels; k++) ek_env_prefilter(&env, k, 0, ek_env_level_height(&env, k), 32);
  ek_env_irradiance(&env);
  f32 worst = 0.0f;
  for (u32 k = 0; k < env.levels; k++) {
    u64 n = (u64)ek_env_level_width(&env, k) * ek_env_level_height(&env, k);
    for (u64 t = 0; t < n; t++) {
      worst = EK_MAX(worst, ek_absf(env.level[k][t * 4u] - 0.5f));
      worst = EK_MAX(worst, ek_absf(env.level[k][t * 4u + 2u] - 1.0f));
    }
  }
  CHECK(worst < 1e-4f);
  for (u32 i = 0; i < 32; i++) {
    ek_vec3_t n = ek_env_dir(((f32)i + 0.5f) / 32.0f, ((f32)(i * 5u % 32u) + 0.5f) / 32.0f);
    f32 basis[9], e[3] = { 0, 0, 0 };
    ek_env_sh_basis(n, basis);
    for (u32 j = 0; j < 9; j++) {
      for (u32 c = 0; c < 3; c++) e[c] += env.sh[j][c] * basis[j];
    }
    CHECK(ek_absf(e[0] - 0.5f) < 0.01f && ek_absf(e[1] - 0.25f) < 0.005f && ek_absf(e[2] - 1.0f) < 0.02f);
  }
  // A sky: brighter up than down, the sun's disc where it should be, none below the horizon.
  ek_env_sky_t sky = { .sun_direction = { 0.0f, -1.0f, -1.0f }, .sun_size = 0.05f, .sun = { 100, 100, 100 },
                       .zenith = { 0.1f, 0.2f, 0.6f }, .horizon = { 0.6f, 0.7f, 0.8f }, .ground = { 0.1f, 0.1f, 0.1f } };
  ek_vec3_t to_sun = ek_vec3_normalize((ek_vec3_t){ 0.0f, 1.0f, 1.0f });
  CHECK(ek_env_sky_sun(&sky, to_sun, 0.1f).x > 50.0f);
  CHECK(ek_env_sky_radiance(&sky, to_sun).x < 50.0f); // the sky alone has no disc
  CHECK(ek_env_sky_sun(&sky, ek_vec3_normalize((ek_vec3_t){ 0.0f, 1.0f, 0.9f }), 0.1f).x == 0.0f);
  CHECK(ek_env_sun_disc(0.0f, 0.01f) == 1.0f && ek_env_sun_disc(2.0f, 0.01f) == 0.0f);
  CHECK(ek_env_sun_disc(0.9f, 0.01f) < ek_env_sun_disc(0.5f, 0.01f)); // darker towards the rim
  // Its disc is in the source (lighting) but not in level 0 (drawn sharp by the renderer).
  {
    ek_env_t se;
    ek_env_init(&se, a, 64);
    ek_env_sky_t at = sky; // the sun on a texel's centre
    ek_vec3_t to = ek_env_dir(40.5f / 64.0f, 8.5f / 32.0f);
    at.sun_direction = ek_vec3_negate(to);
    ek_env_fill_sky(&se, &at, 0, se.height);
    ek_env_set_sun(&se, &at);
    u64 t = (8u * 64u + 40u) * 4u;
    CHECK(se.source[0][t] > 50.0f && se.level[0][t] < 10.0f);
    CHECK(ek_absf(ek_vec3_dot(se.sun_to, to) - 1.0f) < 1e-5f && ek_absf(se.sun_radius - 0.025f) < 1e-6f);
  }
  CHECK(ek_env_sky_radiance(&sky, (ek_vec3_t){ 0, 1, 0 }).z > ek_env_sky_radiance(&sky, (ek_vec3_t){ 0, -1, 0 }).z);
  CHECK(ek_env_sky_radiance(&sky, (ek_vec3_t){ 0, -1, 0 }).x < 0.2f);
  ek_arena_destroy(a);
}

// Dynamic resolution: down at once when the GPU runs over, back up slowly, steady inside the band, held while the
// times are missing, and only ever whole steps between the bounds.
static void test_dynres(u32 *failures) {
  const f32 dt = 1.0f / 60.0f, budget = 16.0f;
  ek_dynres_t d = {0};
  CHECK(ek_dynres_update(&d, 0.0f, budget, dt, 0.5f, 1.0f) == 1.0f); // starts at the max, nothing measured
  for (u32 i = 0; i < 60; i++) ek_dynres_update(&d, 40.0f, budget, dt, 0.5f, 1.0f); // the first second doesn't count
  CHECK(d.scale == 1.0f);
  for (u32 i = 0; i < 30; i++) ek_dynres_update(&d, 40.0f, budget, dt, 0.5f, 1.0f);
  CHECK(d.scale == 0.5f); // 40 ms at full size: as low as allowed
  // At 0.75 a frame costs 9/16 of full size: a GPU that takes 20 ms at full size settles where it fits.
  d = (ek_dynres_t){0};
  for (u32 i = 0; i < 600; i++) {
    f32 s = d.scale > 0.0f ? d.scale : 1.0f;
    ek_dynres_update(&d, 20.0f * s * s, budget, dt, 0.5f, 1.0f);
  }
  f32 settled = d.scale;
  CHECK(settled < 1.0f && settled >= 0.5f);
  CHECK(20.0f * settled * settled <= budget * 0.9f);
  CHECK(ek_floorf(settled / EK_DYNRES_STEP) * EK_DYNRES_STEP == settled);
  u32 changes = 0;
  for (u32 i = 0; i < 600; i++) { // steady: no more changes
    f32 before = d.scale;
    ek_dynres_update(&d, 20.0f * before * before, budget, dt, 0.5f, 1.0f);
    changes += d.scale != before;
  }
  CHECK(changes == 0);
  // A light GPU: back up to full size.
  for (u32 i = 0; i < 600; i++) ek_dynres_update(&d, 3.0f, budget, dt, 0.5f, 1.0f);
  CHECK(d.scale == 1.0f);
  // Missing times (0) and a fixed range keep the scale.
  CHECK(ek_dynres_update(&d, 0.0f, budget, dt, 0.5f, 1.0f) == 1.0f);
  CHECK(ek_dynres_update(&d, 50.0f, 0.0f, dt, 0.5f, 1.0f) == 1.0f);
  CHECK(ek_dynres_update(&d, 50.0f, budget, dt, 0.75f, 0.75f) == 0.75f);
}

static void test_mesh_gen(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(64));
  struct { const char *name; ek_mesh_data_t m; f64 volume; } shapes[] = {
    { "cube", ek_mesh_gen_cube(a, 2.0f, 3.0f, 4.0f), 24.0 },
    { "sphere", ek_mesh_gen_sphere(a, 1.5f, 48, 96), 4.0 / 3.0 * 3.14159265358979 * 1.5 * 1.5 * 1.5 },
    { "cylinder", ek_mesh_gen_cylinder(a, 1.0f, 2.0f, 96), 3.14159265358979 * 2.0 },
    { "cone", ek_mesh_gen_cone(a, 1.0f, 3.0f, 96), 3.14159265358979 },
    { "torus", ek_mesh_gen_torus(a, 2.0f, 0.5f, 96, 48), 2.0 * 3.14159265358979 * 3.14159265358979 * 2.0 * 0.25 },
    { "capsule", ek_mesh_gen_capsule(a, 0.5f, 2.0f, 24, 96),
      3.14159265358979 * 0.25 * 2.0 + 4.0 / 3.0 * 3.14159265358979 * 0.125 },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(shapes); i++) {
    const ek_mesh_data_t *m = &shapes[i].m;
    bool ok = ek_mesh_data_check(m) && mesh_wrong_faces(m) == 0;
    f64 v = mesh_volume(m), err = (v - shapes[i].volume) / shapes[i].volume;
    if (!ok || err < -0.01 || err > 0.01) {
      (*failures)++;
      EK_LOG(EK_LOG_ERROR, "test", "mesh {}: {} faces wrong, volume {} (want {})", sp_fmt_cstr(shapes[i].name),
             sp_fmt_uint(mesh_wrong_faces(m)), sp_fmt_float(v), sp_fmt_float(shapes[i].volume));
    }
    u32 bad_normals = 0;
    for (u32 k = 0; k < m->vertex_count; k++) {
      if (ek_absf(ek_vec3_length(m->normals[k]) - 1.0f) > 1e-4f) bad_normals++;
    }
    CHECK(bad_normals == 0);
  }
  // Open shapes face +Y, counter-clockwise from above.
  ek_mesh_data_t plane = ek_mesh_gen_plane(a, 4.0f, 2.0f, 3, 2), disk = ek_mesh_gen_disk(a, 1.0f, 12);
  CHECK(plane.vertex_count == 12 && plane.index_count == 36 && mesh_wrong_faces(&plane) == 0);
  CHECK(disk.index_count == 36 && mesh_wrong_faces(&disk) == 0);
  ek_mesh_data_t one = ek_mesh_gen_plane(a, 10.0f, 10.0f, 1, 1);
  CHECK(one.vertex_count == 4 && one.index_count == 6 && mesh_wrong_faces(&one) == 0);
  ek_aabb_t pb = ek_mesh_data_bounds(&plane);
  CHECK(near3(pb.min, (ek_vec3_t){ -2, 0, -1 }, 1e-6f) && near3(pb.max, (ek_vec3_t){ 2, 0, 1 }, 1e-6f));
  ek_mesh_data_t tri = ek_mesh_gen_triangle(a, (ek_vec3_t){ 0, 0, 0 }, (ek_vec3_t){ 1, 0, 0 }, (ek_vec3_t){ 0, 1, 0 });
  CHECK(near3(tri.normals[0], (ek_vec3_t){ 0, 0, 1 }, 0.0f) && mesh_wrong_faces(&tri) == 0);
  // Octahedral normals round-trip.
  u32 bad_oct = 0;
  for (u32 i = 0; i < 4000; i++) {
    ek_vec3_t n = ek_vec3_normalize(rand3(50, i, 1.0f));
    if (ek_vec3_length_sq(n) == 0.0f) continue;
    if (!near3(ek_mesh_oct_decode(ek_mesh_oct_encode(n)), n, 1e-4f)) bad_oct++;
  }
  CHECK(bad_oct == 0);
  CHECK(near3(ek_mesh_oct_decode(ek_mesh_oct_encode((ek_vec3_t){ 0, 0, -1 })), (ek_vec3_t){ 0, 0, -1 }, 1e-4f));
  // Smooth normals of a cube without its own: corners point out diagonally.
  ek_mesh_data_t cube = shapes[0].m;
  ek_mesh_data_t bare = cube;
  bare.normals = NULL;
  ek_vec3_t *smooth = EK_PUSH_ARRAY(a, ek_vec3_t, cube.vertex_count);
  ek_mesh_smooth_normals(&bare, smooth);
  u32 outward = 0;
  for (u32 k = 0; k < cube.vertex_count; k++) outward += ek_vec3_dot(smooth[k], cube.positions[k]) > 0.0f;
  CHECK(outward == cube.vertex_count);
  // Bad data is refused.
  u32 bad_index[3] = { 0, 1, 7 };
  ek_vec3_t three[3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
  CHECK(!ek_mesh_data_check(&(ek_mesh_data_t){ .positions = three, .vertex_count = 3, .indices = bad_index, .index_count = 3 }));
  CHECK(!ek_mesh_data_check(&(ek_mesh_data_t){ .positions = three, .vertex_count = 2 }));
  CHECK(ek_mesh_data_check(&(ek_mesh_data_t){ .positions = three, .vertex_count = 3 }));
  ek_arena_destroy(a);
}

// Surfels of a cube: a disc per cell of each face, facing out; of a plane
// with a two-texel texture, each half its texel's colour.
static ek_surfel_part_t surfel_part(ek_arena_t *a, const ek_mesh_data_t *m) {
  ek_mesh_vertex_t *v = EK_PUSH_ARRAY(a, ek_mesh_vertex_t, m->vertex_count);
  ek_mesh_pack(m, v);
  return (ek_surfel_part_t){ .vertices = v, .vertex_count = m->vertex_count, .indices = m->indices,
                             .index_count = m->index_count, .transform = EK_MAT4_IDENTITY, .color = { 1.0f, 1.0f, 1.0f, 1.0f } };
}

typedef struct {
  ek_arena_t *arena;
  const ek_surfel_part_t *part;
  ek_surfels_t out;
} surfel_lanes_t;

static void surfel_lane_body(void *ctx) {
  surfel_lanes_t *t = ctx;
  if (ek_lane_idx() == 0) ek_surfelize(t->arena, t->part, 1, 0.1f, &t->out); // the others help at the barrier
  ek_lane_sync();
}

static void test_surfel(u32 *failures) {
  ek_arena_t *a = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(a, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0)); // scratch arenas
  ek_mesh_data_t cube = ek_mesh_gen_cube(a, 2.0f, 2.0f, 2.0f);
  ek_surfel_part_t part = surfel_part(a, &cube);
  ek_surfels_t s;
  CHECK(ek_surfelize(a, &part, 1, 0.25f, &s) == EK_OK);
  CHECK(s.count == 6u * 8u * 8u);
  u32 off_face = 0, wrong_normal = 0, not_white = 0;
  for (u64 i = 0; i < s.count; i++) {
    const ek_surfel_t *f = &s.surfels[i];
    ek_vec3_t p = { f->position[0], f->position[1], f->position[2] }, n = ek_mesh_oct_decode(f->normal);
    f32 ax = ek_absf(p.x), ay = ek_absf(p.y), az = ek_absf(p.z), m = EK_MAX(ax, EK_MAX(ay, az));
    if (ek_absf(m - 1.0f) > 1e-4f) off_face++;
    ek_vec3_t out = ax == m ? (ek_vec3_t){ p.x > 0 ? 1.0f : -1.0f, 0, 0 } : ay == m ? (ek_vec3_t){ 0, p.y > 0 ? 1.0f : -1.0f, 0 }
                                                                                   : (ek_vec3_t){ 0, 0, p.z > 0 ? 1.0f : -1.0f };
    if (ek_vec3_dot(n, out) < 0.999f) wrong_normal++;
    if (f->color != 0xFFFFFFFFu) not_white++;
  }
  CHECK(off_face == 0 && wrong_normal == 0 && not_white == 0);
  CHECK(s.count && ek_absf(s.surfels[0].radius - 0.25f * 0.7f) < 1e-6f);
  // Moved and scaled: the same cells' worth, where the transform puts them.
  ek_surfel_part_t moved = part;
  moved.transform = ek_mat4_mul(ek_mat4_translate((ek_vec3_t){ 10, 0, 0 }), ek_mat4_scale((ek_vec3_t){ 2, 2, 2 }));
  ek_surfels_t big;
  CHECK(ek_surfelize(a, &moved, 1, 0.5f, &big) == EK_OK && big.count == s.count);
  u32 outside = 0;
  for (u64 i = 0; i < big.count; i++) outside += ek_absf(big.surfels[i].position[0] - 10.0f) > 2.0001f;
  CHECK(outside == 0);

  // A textured plane, red on the left half of its uv, blue on the right.
  ek_mesh_data_t plane = ek_mesh_gen_plane(a, 4.0f, 4.0f, 1, 1);
  ek_surfel_part_t tp = surfel_part(a, &plane);
  const u8 texels[8] = { 255, 0, 0, 255, 0, 0, 255, 255 };
  tp.texture = texels;
  tp.texture_width = 2;
  tp.texture_height = 1;
  tp.texture_clamp = true;
  ek_surfels_t ts;
  CHECK(ek_surfelize(a, &tp, 1, 0.5f, &ts) == EK_OK && ts.count == 64);
  u32 red = 0, blue = 0;
  for (u64 i = 0; i < ts.count; i++) {
    red += ts.surfels[i].color == 0xFF0000FFu;
    blue += ts.surfels[i].color == 0xFFFF0000u;
  }
  CHECK(red == 32 && blue == 32);
  // Half see-through: nothing kept. Bad spacings and too many samples are errors.
  tp.texture = NULL;
  tp.color[3] = 0.25f;
  CHECK(ek_surfelize(a, &tp, 1, 0.5f, &ts) == EK_OK && ts.count == 0);
  CHECK(ek_surfelize(a, &part, 1, 0.0f, &ts) == EK_ERR_INVALID_ARGUMENT);
  ek_mesh_data_t sphere = ek_mesh_gen_sphere(a, 1.5f, 48, 96);
  ek_surfel_part_t sp = surfel_part(a, &sphere);
  CHECK(ek_surfelize(a, &sp, 1, 1e-4f, &ts) == EK_ERR_UNSUPPORTED && ts.count == 0);
  // The same bits on four lanes as on one.
  sp.transform = EK_MAT4_IDENTITY;
  ek_surfels_t solo;
  CHECK(ek_surfelize(a, &sp, 1, 0.1f, &solo) == EK_OK && solo.count > 1000);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  surfel_lanes_t lt = { .arena = a, .part = &sp };
  ek_lane_group_t *four = ek_lane_group_create(a, 4);
  if (four) {
    ek_lane_group_start(four, surfel_lane_body, &lt);
    surfel_lane_body(&lt);
    ek_lane_group_join(four);
    ek_lane_group_destroy(four);
  }
  CHECK(lt.out.count == solo.count && lt.out.samples == solo.samples);
  CHECK(lt.out.count == solo.count && sp_mem_is_equal(lt.out.surfels, solo.surfels, solo.count * sizeof(ek_surfel_t)));
  ek_arena_destroy(a);
}

static void test_mul(u32 *failures) {
  u64 r = 0;
  CHECK(ek_mul_ok(3, 4, &r) && r == 12);
  CHECK(!ek_mul_ok(UINT64_MAX, 2, &r));
}

// ---------------------------------------------------------------------------
// Lanes. The body runs on every lane; failures count atomically.

#define LANE_TEST_LANES 8u
#define LANE_TEST_ITEMS 10000u
#define LANE_TEST_ROUNDS 1000u

typedef struct {
  sp_atomic_u32_t failures;
  ek_range_t ranges[LANE_TEST_LANES];
  sp_atomic_u32_t arrived;
  u64 next;
  sp_atomic_u32_t hits[LANE_TEST_ITEMS];
  u64 orders[LANE_TEST_ITEMS];
  u64 keys[LANE_TEST_ITEMS], tmp_keys[LANE_TEST_ITEMS];
  u32 values[LANE_TEST_ITEMS], tmp_values[LANE_TEST_ITEMS];
  u64 key_or[LANE_TEST_LANES], key_and[LANE_TEST_LANES];
  ek_sort_hist_t hist;
} lane_test_t;

#define LANE_CHECK(t, x)                                                                      \
  do {                                                                                        \
    if (!(x)) {                                                                               \
      sp_atomic_u32_add(&(t)->failures, 1, SP_ATOMIC_RELAXED);                                \
      EK_LOG(EK_LOG_ERROR, "test", "{}:{}: lane {}: CHECK({}) failed", sp_fmt_cstr(__FILE__), \
             sp_fmt_int(__LINE__), sp_fmt_uint(ek_lane_idx()), sp_fmt_cstr(#x));              \
    }                                                                                         \
  } while (0)

static void lane_test_hit(void *ctx, u64 index) {
  lane_test_t *t = ctx;
  sp_atomic_u32_add(&t->hits[index], 1, SP_ATOMIC_RELAXED);
}

static void lane_test_order(void *ctx, u64 index) {
  lane_test_t *t = ctx;
  t->orders[index] = ek_lane_order();
}

// Keys of one kind for the sort test: kind 0 any 64 bits, 1 few distinct
// (stability shows), 2 all equal (no passes), 3 sortable floats of both signs,
// 5 skewed (70% share a top digit: the wide sort's LSD path, its middle
// passes all one digit).
static u64 lane_test_key(u32 kind, u64 i) {
  switch (kind) {
  case 0: return (u64)ek_hash_rand(1, i) << 32 | ek_hash_rand(2, i);
  case 1: return (u64)(ek_hash_rand(3, i) % 5u) << 40;
  case 2: return 77;
  case 5: return (u64)(i % 10u < 7u ? 3u : ek_hash_rand(5, i) % 256u) << 40 | (ek_hash_rand(6, i) & 0xFu);
  default: return ek_sort_f32_key((ek_hash_rand_f32(4, i) - 0.5f) * 1000.0f);
  }
}

// The radix sorts, wide on whatever lanes run it and narrow on lane 0:
// sorted by the bits asked, stable, a permutation. Kind 4 packs the payload
// into the key's low bits and sorts without values.
static void lane_test_sort(lane_test_t *t) {
  u32 idx = ek_lane_idx();
  for (u32 wide = 0; wide < 2; wide++) {
    for (u32 kind = 0; kind < 6; kind++) {
      for (u32 c = 0; c < 3; c++) {
        const u64 counts[] = { 1, 999, LANE_TEST_ITEMS };
        u64 n = counts[c];
        bool packed = kind == 4;
        ek_range_t range = ek_lane_range(n);
        u64 o = 0, a = ~(u64)0;
        for (u64 i = range.min; i < range.max; i++) {
          u64 key = packed ? (u64)(ek_hash_rand(9, i) % 300u) << 32 | i : lane_test_key(kind, i);
          t->keys[i] = key;
          t->values[i] = (u32)i;
          o |= packed ? key & 0xFFFFFFFF00000000ull : key;
          a &= packed ? key | 0x00000000FFFFFFFFull : key;
        }
        t->key_or[idx] = o;
        t->key_and[idx] = a;
        ek_lane_sync();
        for (u32 l = 0; l < ek_lane_count(); l++) {
          o |= t->key_or[l];
          a &= t->key_and[l];
        }
        u32 lo, hi;
        ek_sort_bits(o, a, &lo, &hi);
        u32 *values = packed ? NULL : t->values, *tmp_values = packed ? NULL : t->tmp_values;
        if (wide) {
          ek_sort_u64_wide(t->keys, values, t->tmp_keys, tmp_values, n, lo, hi, &t->hist);
        } else if (idx == 0) {
          ek_sort_u64(t->keys, values, t->tmp_keys, tmp_values, n, lo, hi);
        }
        ek_lane_sync();
        if (idx == 0) {
          u32 wrong = 0;
          for (u64 i = 0; i < n; i++) {
            u64 at = packed ? (u32)t->keys[i] : t->values[i];
            u64 key = packed ? t->keys[i] >> 32 : t->keys[i];
            u64 want = packed ? (u64)(ek_hash_rand(9, at) % 300u) : lane_test_key(kind, at);
            if (key != want) wrong++;
            if (i) {
              u64 prev_at = packed ? (u32)t->keys[i - 1] : t->values[i - 1];
              u64 prev = packed ? t->keys[i - 1] >> 32 : t->keys[i - 1];
              if (prev > key || (prev == key && prev_at >= at)) wrong++;
            }
          }
          LANE_CHECK(t, wrong == 0);
        }
        ek_lane_sync();
      }
    }
  }
}

// Every item hit exactly once, then the marks cleared. Lane 0, after a sync.
static void lane_test_check_hits(lane_test_t *t) {
  u32 wrong = 0;
  for (u32 i = 0; i < LANE_TEST_ITEMS; i++) {
    if (sp_atomic_u32_load(&t->hits[i], SP_ATOMIC_RELAXED) != 1) wrong++;
    sp_atomic_u32_store(&t->hits[i], 0, SP_ATOMIC_RELAXED);
  }
  LANE_CHECK(t, wrong == 0);
}

static void lane_test_body(void *arg) {
  lane_test_t *t = arg;
  u32 lanes = ek_lane_count();
  u32 idx = ek_lane_idx();

  // Ranges tile [0, n) in lane order, shares within one of each other.
  const u64 counts[] = { 0, 1, 7, 8, 1000 };
  for (u32 c = 0; c < EK_ARRAY_COUNT(counts); c++) {
    t->ranges[idx] = ek_lane_range(counts[c]);
    ek_lane_sync();
    if (idx == 0) {
      u64 at = 0;
      for (u32 l = 0; l < lanes; l++) {
        LANE_CHECK(t, t->ranges[l].min == at);
        u64 size = t->ranges[l].max - t->ranges[l].min;
        LANE_CHECK(t, size == counts[c] / lanes || size == counts[c] / lanes + 1);
        at = t->ranges[l].max;
      }
      LANE_CHECK(t, at == counts[c]);
    }
    ek_lane_sync();
  }

  // The barrier: nobody leaves round r before everyone arrived in it.
  for (u32 r = 0; r < LANE_TEST_ROUNDS; r++) {
    sp_atomic_u32_add(&t->arrived, 1, SP_ATOMIC_RELAXED);
    ek_lane_sync();
    LANE_CHECK(t, sp_atomic_u32_load(&t->arrived, SP_ATOMIC_RELAXED) == (r + 1) * lanes);
    ek_lane_sync();
  }

  // Broadcast from every lane in turn.
  for (u32 src = 0; src < lanes; src++) {
    u64 value = idx == src ? 1000u + src : 0;
    ek_lane_bcast_u64(&value, src);
    LANE_CHECK(t, value == 1000u + src);
  }

  // Claim-by-counter: every item exactly once.
  u64 i;
  while ((i = ek_lane_take(&t->next)) < LANE_TEST_ITEMS) lane_test_hit(t, i);
  ek_lane_sync();
  if (idx == 0) lane_test_check_hits(t);
  ek_lane_sync();

  // Assist: lane 0 posts while the others wait at the barrier and help.
  for (u32 r = 0; r < 200; r++) {
    if (idx == 0) {
      ek_lane_assist(lane_test_hit, t, LANE_TEST_ITEMS);
      lane_test_check_hits(t);
    }
    ek_lane_sync();
  }

  // Waking ahead, as the frame loop does: on a steady beat (lanes sleep with an alarm), off it, and without one.
  for (u32 r = 0; r < 40; r++) {
    if (idx == 0) {
      ek_lane_wake(r < 30);
      ek_lane_assist(lane_test_hit, t, LANE_TEST_ITEMS);
      lane_test_check_hits(t);
      u64 until = ek_platform_time_ns() + (r == 20 ? 6000000u : 2000000u);
      while (ek_platform_time_ns() < until) sp_spin_pause();
    }
    ek_lane_sync();
  }

  // ek_lane_order: lane 0's code has an even round, an assist's items the
  // next (odd) one with their index, and lane 0's code after it the next.
  if (idx == 0) {
    u64 before = ek_lane_order();
    LANE_CHECK(t, ((before >> 32) & 1u) == 0 && (u32)before == 0);
    ek_lane_assist(lane_test_order, t, LANE_TEST_ITEMS);
    u32 wrong = 0;
    for (u64 j = 0; j < LANE_TEST_ITEMS; j++) {
      if (t->orders[j] != (((before >> 32) + 1u) << 32 | j)) wrong++;
    }
    LANE_CHECK(t, wrong == 0);
    LANE_CHECK(t, ek_lane_order() == ((before >> 32) + 2u) << 32);
  }
  ek_lane_sync();

  lane_test_sort(t);

  // sp formatting on every lane at once (what logging does): no shared state.
  for (u32 r = 0; r < 2000; r++) {
    c8 buf[64];
    sp_str_r text = sp_fmt_buf(buf, sizeof(buf), "lane {} round {}", sp_fmt_uint(idx), sp_fmt_uint(r));
    u32 lane_back = 0, round_back = 0;
    bool parsed = !text.err && sp_str_starts_with(text.value, sp_str_lit("lane "));
    if (parsed) {
      sp_str_t rest = sp_str_sub(text.value, 5, (s32)text.value.len - 5);
      s32 space = sp_str_find_c8(rest, ' ');
      parsed = space > 0 && sp_parse_u32_ex(sp_str_sub(rest, 0, space), &lane_back) &&
               sp_parse_u32_ex(sp_str_sub(rest, space + 7, (s32)rest.len - space - 7), &round_back);
    }
    if (!parsed || lane_back != idx || round_back != r) {
      LANE_CHECK(t, false && "sp_fmt_buf gave another lane's text");
      break;
    }
  }
  ek_lane_sync();

  // Scratch: the conflicting arena is never handed back.
  ek_temp_t a = ek_scratch_begin(NULL);
  ek_temp_t b = ek_scratch_begin(a.arena);
  LANE_CHECK(t, a.arena != b.arena);
  u8 *bytes = ek_arena_push(b.arena, 64, 8);
  LANE_CHECK(t, all_zero(bytes, 64));
  ek_temp_end(b);
  ek_temp_end(a);
  ek_lane_check_scratch();
}

static void test_lanes(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(16));
  lane_test_t *t = EK_PUSH(arena, lane_test_t);

  ek_lane_group_t *group = ek_lane_group_create(arena, LANE_TEST_LANES);
  CHECK(group != NULL);
  if (group) {
    u32 lanes = ek_lane_group_start(group, lane_test_body, t);
    CHECK(lanes == LANE_TEST_LANES);
    lane_test_body(t); // the calling thread is lane 0
    ek_lane_group_join(group);
    ek_lane_group_destroy(group);
  }

  // A group of one: syncs return at once, assist runs inline.
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  CHECK(one != NULL);
  if (one) {
    ek_lane_enter(ek_lane_group_ctx(one, 0));
    *t = (lane_test_t){0};
    ek_lane_sync();
    CHECK(ek_lane_count() == 1);
    ek_range_t r = ek_lane_range(5);
    CHECK(r.min == 0 && r.max == 5);
    ek_lane_assist(lane_test_hit, t, LANE_TEST_ITEMS);
    lane_test_check_hits(t);
    lane_test_sort(t);
    ek_lane_enter(NULL);
    ek_lane_group_destroy(one);
  }

  *failures += sp_atomic_u32_load(&t->failures, SP_ATOMIC_RELAXED);
  ek_arena_destroy(arena);
}


// ---------------------------------------------------------------------------
// Text: fonts, outlines, shaping and layout (ek/text/). Needs the vendored
// fonts, found from the repository's root; skipped (with a warning) elsewhere.

typedef struct {
  ek_text_t *text;
  ek_font_h sans;
  u64 hashes[EK_LANE_MAX];
  sp_atomic_u32_t failures;
  ek_glyph_atlas_t *atlas, *field;
  ek_slug_store_t *slug;
  u64 glyph_hashes[EK_LANE_MAX]; // what each lane got for every glyph: pixels, not placement
} text_lane_test_t;

static const c8 *const text_samples[] = {
  "Hello, world! AV Wa fi ffl 0123456789",
  "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd8\xb9\xd9\x84\xd9\x8a\xd9\x83\xd9\x85", // Arabic
  "\xe0\xa4\xa8\xe0\xa4\xae\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x87 \xe0\xa4\x95\xe0\xa4\xbf",  // Devanagari
  "abc \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 def\nsecond line, wrapped somewhere",
};

static u64 text_shape_hash(ek_text_t *text, ek_font_h font) {
  u64 h = 1469598103934665603ull;
  for (u32 r = 0; r < 50; r++) {
    for (u32 i = 0; i < EK_ARRAY_COUNT(text_samples); i++) {
      ek_shaped_t shaped;
      if (!ek_text_shape(text, font, sp_cstr_as_str(text_samples[i]), EK_TEXT_DIR_AUTO, &shaped)) return 0;
      h = sp_hash_bytes(shaped.glyphs, (u64)shaped.glyph_count * sizeof(ek_shaped_glyph_t), h);
      h = sp_hash_bytes(shaped.runs, (u64)shaped.run_count * sizeof(ek_shaped_run_t), h);
    }
  }
  return h;
}

// Every lane asks the shared atlases and the Slug store for the same glyphs,
// in a different order, at once: each must come back whole (the same pixels
// and curves whoever built it).
static void text_lane_glyphs(text_lane_test_t *t) {
  u32 lane = ek_lane_idx();
  u64 h = 1469598103934665603ull;
  for (u32 k = 0; k < 94u; k++) {
    u32 c = 33u + (k * 37u + lane * 11u) % 94u;
    u32 glyph = ek_text_glyph_index(t->text, t->sans, c);
    for (u32 size = 10; size < 30; size += 6) {
      ek_atlas_glyph_t g;
      if (ek_glyph_atlas_get(t->atlas, t->sans, glyph, (f32)size, c & 3u, &g) == EK_ATLAS_OK) {
        h ^= sp_hash_bytes(&(u32[4]){ c, size, g.width, g.height }, 16, 0) + (u64)(u16)g.left * 31u + (u64)(u16)g.top;
      }
    }
    ek_atlas_glyph_t fg;
    if (ek_glyph_atlas_get(t->field, t->sans, glyph, 0.0f, 0, &fg) == EK_ATLAS_OK) h ^= (u64)c * fg.width * fg.height;
    ek_slug_glyph_t sg;
    if (ek_slug_get(t->slug, t->sans, glyph, &sg) == EK_SLUG_OK) {
      h ^= sp_hash_bytes(ek_slug_words(t->slug) + sg.offset, (u64)sg.words * 4u, c);
    }
  }
  t->glyph_hashes[lane] = h;
}

static void text_lane_body(void *arg) {
  text_lane_test_t *t = arg;
  t->hashes[ek_lane_idx()] = text_shape_hash(t->text, t->sans);
  text_lane_glyphs(t);
  ek_lane_sync();
}

static ek_font_h test_font(ek_text_t *text, ek_arena_t *arena, const c8 *path) {
  sp_mem_slice_t file;
  if (ek_platform_file_read(NULL, arena, sp_cstr_as_str(path), &file) != EK_OK) return (ek_font_h){0};
  return ek_text_font_load(text, file, sp_cstr_as_str(path));
}

static u32 shaped_width_count(const ek_shaped_t *s, f32 *width) {
  *width = 0.0f;
  for (u32 i = 0; i < s->glyph_count; i++) *width += s->glyphs[i].advance;
  return s->glyph_count;
}


// The ground truth for coverage: scanlines 32 to a pixel row, each exact
// horizontally (winding intervals), against curves cut into 64 chords.
// Error: under 1/32 of a pixel row's coverage at horizontal edges.
#define TRUTH_ROWS 32u
static void truth_raster(const ek_glyph_outline_t *o, f32 size, f32 shift_x, s32 x0, s32 y0, s32 w, s32 h, f32 *cov,
                         ek_arena_t *arena) {
  u32 nseg = o->curve_count * 64u;
  ek_vec2_t *a = EK_PUSH_ARRAY(arena, ek_vec2_t, nseg), *b = EK_PUSH_ARRAY(arena, ek_vec2_t, nseg);
  for (u32 i = 0; i < o->curve_count; i++) {
    const ek_curve_t *c = &o->curves[i];
    for (u32 k = 0; k < 64u; k++) {
      f32 t0 = (f32)k / 64.0f, t1 = (f32)(k + 1u) / 64.0f;
      f32 u0 = 1.0f - t0, u1 = 1.0f - t1;
      ek_vec2_t p = { u0 * u0 * c->p0.x + 2 * u0 * t0 * c->p1.x + t0 * t0 * c->p2.x,
                      u0 * u0 * c->p0.y + 2 * u0 * t0 * c->p1.y + t0 * t0 * c->p2.y };
      ek_vec2_t q = { u1 * u1 * c->p0.x + 2 * u1 * t1 * c->p1.x + t1 * t1 * c->p2.x,
                      u1 * u1 * c->p0.y + 2 * u1 * t1 * c->p1.y + t1 * t1 * c->p2.y };
      a[i * 64u + k] = (ek_vec2_t){ p.x * size + shift_x - (f32)x0, -p.y * size - (f32)y0 };
      b[i * 64u + k] = (ek_vec2_t){ q.x * size + shift_x - (f32)x0, -q.y * size - (f32)y0 };
    }
  }
  f32 *xs = EK_PUSH_ARRAY(arena, f32, nseg);
  s32 *ws = EK_PUSH_ARRAY(arena, s32, nseg);
  EK_MEM_ZERO(cov, (u64)w * (u64)h * sizeof(f32));
  for (s32 py = 0; py < h; py++) {
    for (u32 r = 0; r < TRUTH_ROWS; r++) {
      f32 sy = (f32)py + ((f32)r + 0.5f) / (f32)TRUTH_ROWS;
      u32 n = 0;
      for (u32 i = 0; i < nseg; i++) {
        f32 ya = a[i].y, yb = b[i].y;
        if ((ya <= sy && yb > sy) || (yb <= sy && ya > sy)) {
          f32 x = a[i].x + (sy - ya) / (yb - ya) * (b[i].x - a[i].x);
          s32 wd = yb > ya ? 1 : -1;
          u32 j = n++;
          while (j > 0 && xs[j - 1u] > x) { xs[j] = xs[j - 1u]; ws[j] = ws[j - 1u]; j--; }
          xs[j] = x;
          ws[j] = wd;
        }
      }
      s32 winding = 0;
      for (u32 i = 0; i + 1u < n; i++) {
        winding += ws[i];
        if (!winding) continue;
        f32 l = EK_MAX(xs[i], 0.0f), rr = EK_MIN(xs[i + 1u], (f32)w);
        for (s32 px = (s32)ek_floorf(l); px < w && (f32)px < rr; px++) {
          f32 overlap = EK_MIN(rr, (f32)(px + 1)) - EK_MAX(l, (f32)px);
          if (overlap > 0.0f) cov[(u64)py * (u64)w + (u64)px] += overlap / (f32)TRUTH_ROWS;
        }
      }
    }
  }
}

// Our rasterizer, glyph by glyph (printable ASCII at UI sizes and subpixel
// offsets), against the ground truth above.
static void test_raster(u32 *failures, ek_text_t *text, ek_font_h font, ek_arena_t *arena) {
  const f32 sizes[] = { 9.0f, 13.0f, 16.0f, 24.0f, 48.0f };
  const f32 shifts[] = { 0.0f, 0.25f, 0.5f };
  u64 total = 0, glyphs = 0;
  f64 sum = 0.0;
  f32 worst = 0.0f;
  for (u32 si = 0; si < EK_ARRAY_COUNT(sizes); si++) {
    for (u32 hi = 0; hi < EK_ARRAY_COUNT(shifts); hi++) {
      for (u32 c = 33; c < 127; c++) {
        ek_temp_t temp = ek_temp_begin(arena);
        u32 glyph = ek_text_glyph_index(text, font, c);
        ek_glyph_outline_t o;
        ek_glyph_bitmap_t ours;
        CHECK(ek_text_glyph_outline(text, font, glyph, arena, &o));
        CHECK(ek_text_raster(&o, sizes[si], shifts[hi], 0.0f, arena, &ours));
        f32 *truth = EK_PUSH_ARRAY(arena, f32, (u64)ours.width * (u64)ours.height + 1u);
        truth_raster(&o, sizes[si], shifts[hi], ours.x, ours.y, ours.width, ours.height, truth, arena);
        for (s32 i = 0; i < ours.width * ours.height; i++) {
          f32 d = ek_absf((f32)ours.pixels[i] / 255.0f - EK_MIN(truth[i], 1.0f)) * 255.0f;
          worst = EK_MAX(worst, d);
          sum += (f64)d;
          total++;
        }
        glyphs++;
        ek_temp_end(temp);
      }
    }
  }
  f64 mean = total ? sum / (f64)total : 0.0;
  EK_LOG(EK_LOG_INFO, "test", "raster: {} glyphs, against the truth mean {} / 255, worst {}", sp_fmt_uint(glyphs),
         sp_fmt_float(mean), sp_fmt_float((f64)worst));
  CHECK(mean < 0.5);   // measured 0.21 (2026-11-22)
  CHECK(worst < 8.0f); // 4.6: the truth's own row sampling
}

// Slug's coverage (the shader's function, in C) against the rasterizer at
// pixel centres. Slug ramps each ray over a pixel instead of integrating
// area, so edges differ a little; inside and outside must agree exactly.
static void test_slug(u32 *failures, ek_text_t *text, ek_font_h font, ek_arena_t *arena) {
  ek_slug_store_t *store = ek_slug_store_create(arena, text, EK_MB(4));
  const f32 sizes[] = { 12.0f, 24.0f, 64.0f };
  f64 sum = 0.0;
  u64 total = 0, solid_wrong = 0;
  for (u32 c = 33; c < 127; c++) {
    u32 glyph = ek_text_glyph_index(text, font, c);
    ek_slug_glyph_t sg;
    CHECK(ek_slug_get(store, font, glyph, &sg) == EK_SLUG_OK);
    ek_slug_glyph_t again;
    CHECK(ek_slug_get(store, font, glyph, &again) == EK_SLUG_OK && again.offset == sg.offset);
    for (u32 si = 0; si < EK_ARRAY_COUNT(sizes); si++) {
      ek_temp_t temp = ek_temp_begin(arena);
      f32 size = sizes[si];
      ek_glyph_outline_t o;
      ek_glyph_bitmap_t bm;
      ek_text_glyph_outline(text, font, glyph, arena, &o);
      ek_text_raster(&o, size, 0.0f, 0.0f, arena, &bm);
      for (s32 y = 0; y < bm.height; y++) {
        for (s32 x = 0; x < bm.width; x++) {
          // The pixel's centre in ems (y up).
          f32 ex = ((f32)(bm.x + x) + 0.5f) / size, ey = -((f32)(bm.y + y) + 0.5f) / size;
          f32 s = ek_slug_coverage(ek_slug_words(store), sg.offset, ex, ey, size, size, false);
          f32 r = (f32)bm.pixels[y * bm.width + x] / 255.0f;
          sum += (f64)ek_absf(s - r);
          total++;
          if ((r == 0.0f || r == 1.0f) && ek_absf(s - r) > 0.5f) solid_wrong++;
        }
      }
      ek_temp_end(temp);
    }
  }
  f64 mean = sum / (f64)total * 255.0;
  EK_LOG(EK_LOG_INFO, "test", "slug vs raster: {} pixels, mean |diff| {} / 255, {} solid pixels wrong; store {} KB",
         sp_fmt_uint(total), sp_fmt_float(mean), sp_fmt_uint(solid_wrong), sp_fmt_uint(ek_slug_used(store) * 4u / 1024u));
  CHECK(mean < 8.0);
  CHECK(solid_wrong == 0);
}

// A field's channel at (x, y) field pixels, bilinear like a GPU sampler
// (texel centres at +0.5, clamped at the edges).
static f32 field_sample(const ek_glyph_bitmap_t *f, f32 x, f32 y, u32 ch) {
  x -= 0.5f;
  y -= 0.5f;
  s32 x0 = (s32)ek_floorf(x), y0 = (s32)ek_floorf(y);
  f32 fx = x - (f32)x0, fy = y - (f32)y0;
  f32 v[4];
  for (u32 k = 0; k < 4; k++) {
    s32 xx = EK_CLAMP(x0 + (s32)(k & 1u), 0, f->width - 1), yy = EK_CLAMP(y0 + (s32)(k >> 1), 0, f->height - 1);
    v[k] = (f32)f->pixels[((u64)yy * (u64)f->width + (u64)xx) * f->channels + ch] / 255.0f;
  }
  return (v[0] * (1 - fx) + v[1] * fx) * (1 - fy) + (v[2] * (1 - fx) + v[3] * fx) * fy;
}

// Fields against the exact raster, rebuilt as the shader does: at the field's
// size and magnified. MTSDF keeps corners: past 1x it must beat the SDF.
static void test_field(u32 *failures, ek_text_t *text, ek_font_h font, ek_arena_t *arena) {
  const f32 scales[] = { 1.0f, 2.0f, 4.0f };
  f64 err[2][3] = { { 0 } };
  u64 n[3] = { 0 };
  const c8 *chars = "AEKMNVWXZaegkmswx0123456789@&%#";
  for (u32 ci = 0; chars[ci]; ci++) {
    u32 glyph = ek_text_glyph_index(text, font, (u8)chars[ci]);
    ek_temp_t temp = ek_temp_begin(arena);
    ek_glyph_outline_t o;
    ek_text_glyph_outline(text, font, glyph, arena, &o);
    ek_glyph_bitmap_t f[2];
    CHECK(ek_text_field(&o, EK_FIELD_SIZE, EK_FIELD_RANGE, false, arena, &f[0]) && f[0].channels == 1);
    CHECK(ek_text_field(&o, EK_FIELD_SIZE, EK_FIELD_RANGE, true, arena, &f[1]) && f[1].channels == 4);
    for (u32 si = 0; si < EK_ARRAY_COUNT(scales); si++) {
      f32 size = EK_FIELD_SIZE * scales[si];
      ek_glyph_bitmap_t r;
      ek_text_raster(&o, size, 0.0f, 0.0f, arena, &r);
      f32 px_range = EK_FIELD_RANGE * scales[si];
      for (s32 y = 0; y < r.height; y++) {
        for (s32 x = 0; x < r.width; x++) {
          // The target pixel's centre, in field pixels from the field's top left.
          f32 fx = ((f32)(r.x + x) + 0.5f) / scales[si] - (f32)f[0].x;
          f32 fy = ((f32)(r.y + y) + 0.5f) / scales[si] - (f32)f[0].y;
          f32 truth = (f32)r.pixels[y * r.width + x] / 255.0f;
          for (u32 m = 0; m < 2; m++) {
            f32 sd = m == 0 ? field_sample(&f[0], fx, fy, 0)
                            : ek_field_median(field_sample(&f[1], fx, fy, 0), field_sample(&f[1], fx, fy, 1),
                                              field_sample(&f[1], fx, fy, 2));
            f32 cov = EK_CLAMP((sd - 0.5f) * px_range + 0.5f, 0.0f, 1.0f);
            err[m][si] += (f64)ek_absf(cov - truth);
          }
          n[si]++;
        }
      }
    }
    ek_temp_end(temp);
  }
  for (u32 si = 0; si < 3; si++) {
    f64 sdf = err[0][si] / (f64)n[si] * 255.0, msdf = err[1][si] / (f64)n[si] * 255.0;
    EK_LOG(EK_LOG_INFO, "test", "fields at {}x ({} px/em): SDF mean |diff| {} / 255, MTSDF {}", sp_fmt_float((f64)scales[si]),
           sp_fmt_float((f64)(EK_FIELD_SIZE * scales[si])), sp_fmt_float(sdf), sp_fmt_float(msdf));
    CHECK(msdf < 6.0);
    if (si > 0) CHECK(msdf < sdf);
  }
}


// The platform's pure parts: drops through scripts and the snapshot, key labels,
// the URL filter, the event queue's strings.
static void test_platform_pure(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(4));
  // A script with drops and a monitor change, parsed, written back, parsed again.
  sp_str_t text = sp_str_lit("0 resize 800 600\n3 drop 10 20 \"/tmp/a file.png\"\n3 drop 30 40 \"b.txt\"\n5 monitors_changed\n");
  ek_script_t script;
  ek_script_error_t err;
  CHECK(ek_script_parse(arena, arena, text, &script, &err) == EK_OK);
  u32 drops = 0;
  for (u64 i = 0; i < script.count; i++) {
    if (script.items[i].kind != EK_SCRIPT_DROP) continue;
    drops++;
    CHECK(script.items[i].frame == 3 && script.items[i].event.type == EK_EVENT_FILE_DROPPED);
  }
  CHECK(drops == 2);
  CHECK(ek_script_parse(arena, arena, sp_str_lit("1 drop 10 \"x\"\n"), &script, &err) != EK_OK);
  // The queue's strings and the snapshot.
  ek_event_queue_t *q = EK_PUSH(arena, ek_event_queue_t);
  u32 a = ek_event_push_string(q, sp_str_lit("/tmp/a file.png")), b = ek_event_push_string(q, sp_str_lit("b.txt"));
  CHECK(a == 0 && b == 1);
  ek_event_push(q, (ek_event_t){ .type = EK_EVENT_FILE_DROPPED, .drop = { 10, 20, a } });
  ek_event_push(q, (ek_event_t){ .type = EK_EVENT_FILE_DROPPED, .drop = { 30, 40, b } });
  ek_event_push(q, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
  ek_input_t *in = EK_PUSH(arena, ek_input_t);
  ek_input_update(in, ek_event_queue_events(q));
  CHECK(in->drop_count == 2 && in->monitors_changed);
  CHECK(sp_str_equal(sp_str(in->drop_text + in->drops[1].offset, in->drops[1].len), sp_str_lit("b.txt")));
  CHECK(in->drops[0].pos.x == 10.0f && in->drops[1].pos.y == 40.0f);
  // Written as a script line and read back.
  c8 buf[512];
  ek_script_text_t out = { .data = buf, .cap = sizeof(buf) };
  ek_script_write_frame(&out, 7, EK_SCRIPT_DEFAULT_DT, EK_SCRIPT_DEFAULT_DT, ek_event_queue_events(q));
  sp_str_t written = { .data = buf, .len = (u32)out.len };
  CHECK(sp_str_contains(written, sp_str_lit("7 drop 10 20 \"/tmp/a file.png\"")));
  CHECK(sp_str_contains(written, sp_str_lit("7 monitors_changed")));
  ek_input_update(in, (ek_events_t){0});
  CHECK(in->drop_count == 0 && !in->monitors_changed);
  ek_event_queue_clear(q);
  CHECK(q->string_count == 0 && q->count == 0);
  // Key labels: upper-cased letters, Latin-1, names for what types nothing.
  sp_str_t l = ek_platform_key_label_from(EK_KEY_Q, 'a', arena);
  CHECK(sp_str_equal(l, sp_str_lit("A")));
  l = ek_platform_key_label_from(EK_KEY_SEMICOLON, 0xE7, arena); // c cedilla -> C cedilla
  CHECK(sp_str_equal(l, sp_str_lit("\xc3\x87")));
  CHECK(sp_str_equal(ek_platform_key_label_from(EK_KEY_SPACE, ' ', arena), sp_cstr_as_str(ek_key_name(EK_KEY_SPACE))));
  CHECK(sp_str_equal(ek_platform_key_label_from(EK_KEY_F1, 0, arena), sp_cstr_as_str(ek_key_name(EK_KEY_F1))));
  CHECK(sp_str_equal(ek_platform_key_label_from(EK_KEY_1, 0x20AC, arena), sp_str_lit("\xe2\x82\xac"))); // euro sign
  // URLs: web and mail only, no spaces or controls.
  CHECK(ek_platform_url_allowed(sp_str_lit("https://example.com/a?b=c")));
  CHECK(ek_platform_url_allowed(sp_str_lit("mailto:someone@example.com")));
  CHECK(!ek_platform_url_allowed(sp_str_lit("file:///etc/passwd")));
  CHECK(!ek_platform_url_allowed(sp_str_lit("javascript:alert(1)")));
  CHECK(!ek_platform_url_allowed(sp_str_lit("https://example.com/a b")));
  CHECK(!ek_platform_url_allowed(sp_str_lit("https://x\n--y")));
  CHECK(!ek_platform_url_allowed(sp_str_lit("")));
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// The font reader (ek/text/ek_ttf.h). When it was written it was held to stb_truetype (which it replaced) and to
// FreeType on HarfBuzz's 537 test fonts; these hashes keep what it answered then. The test fonts and what each is
// for: tests/data/fonts/README.md.

static void ttf_fnv(u64 *h, const void *p, u64 n) {
  const u8 *b = p;
  for (u64 i = 0; i < n; i++) *h = (*h ^ b[i]) * 0x100000001B3ull;
}

// Everything the reader says about a font at its current instance (cmap, kerning and names only at the default).
static void ttf_digest(const ek_ttf_t *f, bool all, ek_arena_t *arena, u64 *h) {
  ek_ttf_metrics_t m;
  ek_ttf_metrics(f, &m);
  const s32 fields[] = { // one by one: the struct's padding isn't part of the answer
    m.ascent, m.descent, m.line_gap, m.has_typo, m.typo_ascent, m.typo_descent, m.typo_line_gap, m.win_ascent,
    m.win_descent, m.x_height, m.cap_height, m.has_vertical, m.vert_ascent, m.vert_descent, m.vert_line_gap, m.x0, m.y0,
    m.x1, m.y1, m.has_underline, m.underline_position, m.underline_thickness, m.strikeout_position, m.strikeout_size,
  };
  ttf_fnv(h, fields, sizeof(fields));
  ttf_fnv(h, &f->glyph_count, 4);
  for (u32 g = 0; g < f->glyph_count; g++) {
    f32 v[4];
    ek_ttf_hmetrics(f, g, &v[0], &v[1]);
    ek_ttf_vmetrics(f, g, &v[2], &v[3]);
    ttf_fnv(h, v, sizeof(v));
    ek_ttf_box_t box;
    bool has = ek_ttf_glyph_box(f, g, &box), empty = ek_ttf_glyph_empty(f, g);
    ttf_fnv(h, &has, 1), ttf_fnv(h, &empty, 1), ttf_fnv(h, &box, sizeof(box));
    ek_temp_t t = ek_temp_begin(arena);
    ek_ttf_outline_t o;
    ek_err_t err = ek_ttf_outline(f, g, arena, &o);
    ttf_fnv(h, &err, sizeof(err)), ttf_fnv(h, &o.count, 4), ttf_fnv(h, o.v, (u64)o.count * sizeof(ek_ttf_vertex_t));
    ek_temp_end(t);
    sp_mem_slice_t svg = ek_ttf_svg(f, g);
    ttf_fnv(h, &svg.len, sizeof(svg.len));
  }
  if (!all) return;
  for (u32 cp = 0; cp <= 0x10FFFFu; cp++) {
    u32 g = ek_ttf_glyph(f, cp);
    if (g) ttf_fnv(h, &cp, 4), ttf_fnv(h, &g, 4);
  }
  if (f->cmap_uvs) {
    for (u32 cp = 0x9000; cp < 0x9100; cp++) {
      for (u32 sel = 0xE01E0; sel <= 0xE01EF; sel++) {
        u32 g = ek_ttf_glyph_variant(f, cp, sel);
        ttf_fnv(h, &g, 4);
      }
    }
  }
  u32 set[600], n = 0;
  for (u32 cp = 0x20; cp < 0x250 && n < 600; cp++) {
    u32 g = ek_ttf_glyph(f, cp);
    if (g) set[n++] = g;
  }
  for (u32 i = 0; i < n; i++) {
    for (u32 j = 0; j < n; j++) {
      s32 k = ek_ttf_kern(f, set[i], set[j]);
      if (k) ttf_fnv(h, &set[i], 4), ttf_fnv(h, &set[j], 4), ttf_fnv(h, &k, 4);
    }
  }
  u32 names = ek_ttf_name_count(f);
  for (u32 i = 0; i < names; i++) {
    ek_ttf_name_t r = ek_ttf_name_at(f, i);
    sp_mem_slice_t str = ek_ttf_name(f, r.platform, r.encoding, r.language, r.name_id);
    ttf_fnv(h, &r, sizeof(r)), ttf_fnv(h, str.data, str.len);
  }
  c8 full[128];
  u32 len = ek_ttf_name_default(f, full, sizeof(full));
  ttf_fnv(h, full, len);
}

// Every call on a broken font: nothing may read outside the file (the verification build's ASan says).
static void ttf_exercise(sp_mem_slice_t file, ek_arena_t *arena) {
  u32 count = EK_MIN(ek_ttf_count(file), 4u);
  for (u32 i = 0; i < count; i++) {
    ek_ttf_t f;
    if (ek_ttf_open(&f, file, i) != EK_OK) continue;
    u64 h = 0;
    ttf_digest(&f, false, arena, &h);
    for (u32 cp = 0; cp < 0x400u; cp++) ek_ttf_glyph(&f, cp), ek_ttf_glyph_variant(&f, cp, 0xFE00u);
    for (u32 g = 0; g < 8u; g++) ek_ttf_kern(&f, g, 7u - g);
    ek_ttf_kern_table(&f, NULL, 0);
    c8 name[64];
    ek_ttf_name_default(&f, name, sizeof(name));
    ek_ttf_find(file, sp_str_lit("Test"), 0);
    ek_ttf_axis_t axes[EK_TTF_MAX_AXES];
    u32 n = ek_ttf_axes(&f, axes, EK_TTF_MAX_AXES);
    if (n) {
      f32 c[EK_TTF_MAX_AXES];
      for (u32 a = 0; a < n; a++) c[a] = axes[a].max;
      ek_ttf_set_variation(&f, c, n);
      ttf_digest(&f, false, arena, &h);
    }
  }
}

typedef struct {
  u8 *p;
  u32 n;
} ttf_buf_t;

static void tb_u16(ttf_buf_t *b, u32 v) {
  b->p[b->n++] = (u8)(v >> 8), b->p[b->n++] = (u8)v;
}

static void tb_u32(ttf_buf_t *b, u32 v) {
  tb_u16(b, v >> 16), tb_u16(b, v & 0xFFFFu);
}

static void tb_bytes(ttf_buf_t *b, const void *p, u32 n) {
  EK_MEM_COPY(b->p + b->n, p, n);
  b->n += n;
}

// A font made here for what no test font has: cmap format 0, a kern table, Mac Roman names, style matching, SVG
// documents, a scaled composite with a scaled offset, glyphs past the long horizontal metrics.
static sp_mem_slice_t ttf_synthetic(ek_arena_t *arena) {
  enum { HEAD, HHEA, MAXP, OS2, HMTX, CMAP, LOCA, GLYF, KERN, NAME, POST, SVG, TABLES };
  static const c8 tags[TABLES][5] = { "head", "hhea", "maxp", "OS/2", "hmtx", "cmap", "loca", "glyf", "kern", "name",
                                      "post", "SVG " };
  ttf_buf_t t[TABLES];
  for (u32 i = 0; i < TABLES; i++) t[i] = (ttf_buf_t){ EK_PUSH_ARRAY(arena, u8, 512), 0 };
  ttf_buf_t *b = &t[HEAD];
  tb_u32(b, 0x00010000), tb_u32(b, 0), tb_u32(b, 0), tb_u32(b, 0x5F0F3CF5), tb_u16(b, 0), tb_u16(b, 1000);
  for (u32 i = 0; i < 4; i++) tb_u32(b, 0); // created, modified
  tb_u16(b, 0), tb_u16(b, (u32)(u16)-100), tb_u16(b, 600), tb_u16(b, 700); // box
  tb_u16(b, 1), tb_u16(b, 8), tb_u16(b, 2), tb_u16(b, 0), tb_u16(b, 0); // macStyle bold, lowest size, hint, loca short
  b = &t[HHEA];
  tb_u32(b, 0x00010000), tb_u16(b, 800), tb_u16(b, (u32)(u16)-200), tb_u16(b, 90);
  for (u32 i = 0; i < 12; i++) tb_u16(b, 0);
  tb_u16(b, 3); // numberOfHMetrics: glyph 3 has a bearing only
  b = &t[MAXP];
  tb_u32(b, 0x00005000), tb_u16(b, 4);
  b = &t[OS2];
  for (u32 i = 0; i < 48; i++) tb_u16(b, 0);
  b->p[0] = 0, b->p[1] = 2;                                         // version 2
  b->p[26] = 0, b->p[27] = 60, b->p[28] = 1, b->p[29] = 0x2C;       // strikeout size 60, position 300
  b->p[68] = 3, b->p[69] = 0x20, b->p[70] = 0xFF, b->p[71] = 0x38;  // typo ascender 800, descender -200
  b->p[86] = 1, b->p[87] = 0xF4, b->p[88] = 2, b->p[89] = 0xBC;     // x height 500, cap height 700
  b = &t[HMTX];
  tb_u16(b, 500), tb_u16(b, 0), tb_u16(b, 600), tb_u16(b, 10), tb_u16(b, 650), tb_u16(b, 0), tb_u16(b, 25);
  b = &t[CMAP]; // format 0 for Unicode 2.0 BMP: 'A' 1, 'B' 2, 'C' 3
  tb_u16(b, 0), tb_u16(b, 1), tb_u16(b, 0), tb_u16(b, 3), tb_u32(b, 12);
  tb_u16(b, 0), tb_u16(b, 262), tb_u16(b, 0);
  for (u32 c = 0; c < 256; c++) b->p[b->n++] = c == 'A' ? 1u : c == 'B' ? 2u : c == 'C' ? 3u : 0u;
  b = &t[GLYF];
  u32 loca[5];
  loca[0] = loca[1] = 0; // glyph 0: empty
  // glyph 1: a triangle, three on-curve points
  tb_u16(b, 1), tb_u16(b, 0), tb_u16(b, 0), tb_u16(b, 600), tb_u16(b, 700), tb_u16(b, 2), tb_u16(b, 0);
  const u8 tri[] = { 1, 1, 1, /* x */ 0x00, 0x00, 0x01, 0x2C, 0x01, 0x2C, /* y */ 0x00, 0x00, 0x02, 0xBC, 0xFD, 0x44 };
  tb_bytes(b, tri, sizeof(tri)); // x: 0, +300, +300; y: 0, +700, -700
  if (b->n & 1u) b->p[b->n++] = 0;
  loca[2] = b->n;
  // glyph 2: on (0,0), off (100,100), off (200,100), on (300,0): two quadratics through an implied point
  tb_u16(b, 1), tb_u16(b, 0), tb_u16(b, 0), tb_u16(b, 300), tb_u16(b, 100), tb_u16(b, 3), tb_u16(b, 0);
  const u8 arc[] = { 1, 0, 0, 1, /* x */ 0, 0, 0, 100, 0, 100, 0, 100, /* y */ 0, 0, 0, 100, 0, 0, 0xFF, 0x9C };
  tb_bytes(b, arc, sizeof(arc));
  loca[3] = b->n;
  // glyph 3: glyph 1 at half size, offset (100, 50) scaled with it (SCALED_COMPONENT_OFFSET: 50, 25)
  tb_u16(b, (u32)(u16)-1), tb_u16(b, 0), tb_u16(b, 0), tb_u16(b, 400), tb_u16(b, 400);
  tb_u16(b, 0x0001 | 0x0002 | 0x0008 | 0x0800), tb_u16(b, 1), tb_u16(b, 100), tb_u16(b, 50), tb_u16(b, 0x2000);
  loca[4] = b->n;
  b = &t[LOCA];
  for (u32 i = 0; i < 5; i++) tb_u16(b, loca[i] / 2u);
  b = &t[KERN];
  tb_u16(b, 0), tb_u16(b, 1), tb_u16(b, 0), tb_u16(b, 14 + 12), tb_u16(b, 1), tb_u16(b, 2), tb_u16(b, 12), tb_u16(b, 1),
    tb_u16(b, 0);
  tb_u16(b, 1), tb_u16(b, 2), tb_u16(b, (u32)(u16)-50), tb_u16(b, 2), tb_u16(b, 1), tb_u16(b, 30);
  b = &t[NAME]; // Mac Roman family and full name, Windows family and subfamily
  const c8 mac_family[] = "Synth", mac_full[] = "Synth T\x8Est"; // 0x8E: e acute
  const u8 win_family[] = { 0, 'S', 0, 'y', 0, 'n', 0, 't', 0, 'h' }, win_sub[] = { 0, 'B', 0, 'o', 0, 'l', 0, 'd' };
  u32 len[4] = { 5, 10, sizeof(win_family), sizeof(win_sub) }, at = 0;
  tb_u16(b, 0), tb_u16(b, 4), tb_u16(b, 6 + 4 * 12);
  const u16 ids[4][4] = { { 1, 0, 0, 1 }, { 1, 0, 0, 4 }, { 3, 1, 0x409, 1 }, { 3, 1, 0x409, 2 } };
  for (u32 i = 0; i < 4; i++) {
    for (u32 k = 0; k < 4; k++) tb_u16(b, ids[i][k]);
    tb_u16(b, len[i]), tb_u16(b, at);
    at += len[i];
  }
  tb_bytes(b, mac_family, 5), tb_bytes(b, mac_full, 10), tb_bytes(b, win_family, sizeof(win_family));
  tb_bytes(b, win_sub, sizeof(win_sub));
  b = &t[POST];
  tb_u32(b, 0x00030000), tb_u32(b, 0), tb_u16(b, (u32)(u16)-100), tb_u16(b, 50);
  for (u32 i = 0; i < 5; i++) tb_u32(b, 0);
  b = &t[SVG]; // glyphs 1 and 2 share one document
  tb_u16(b, 0), tb_u32(b, 10), tb_u32(b, 0), tb_u16(b, 1), tb_u16(b, 1), tb_u16(b, 2), tb_u32(b, 14), tb_u32(b, 6);
  tb_bytes(b, "<svg/>", 6);

  ttf_buf_t out = { EK_PUSH_ARRAY(arena, u8, 8192), 0 };
  tb_u32(&out, 0x00010000), tb_u16(&out, TABLES), tb_u16(&out, 0), tb_u16(&out, 0), tb_u16(&out, 0);
  u32 offset = 12u + 16u * TABLES;
  for (u32 i = 0; i < TABLES; i++) {
    tb_bytes(&out, tags[i], 4), tb_u32(&out, 0), tb_u32(&out, offset), tb_u32(&out, t[i].n);
    offset += (t[i].n + 3u) & ~3u;
  }
  for (u32 i = 0; i < TABLES; i++) {
    tb_bytes(&out, t[i].p, t[i].n);
    while (out.n & 3u) out.p[out.n++] = 0;
  }
  return (sp_mem_slice_t){ .data = out.p, .len = out.n };
}

static void test_ttf_synthetic(u32 *failures, ek_arena_t *arena) {
  sp_mem_slice_t file = ttf_synthetic(arena);
  ek_ttf_t f;
  CHECK(ek_ttf_count(file) == 1 && ek_ttf_open(&f, file, 0) == EK_OK && f.glyph_count == 4);
  CHECK(ek_ttf_glyph(&f, 'A') == 1 && ek_ttf_glyph(&f, 'C') == 3 && ek_ttf_glyph(&f, 'D') == 0 && ek_ttf_glyph(&f, 0x141) == 0);
  ek_ttf_metrics_t m;
  ek_ttf_metrics(&f, &m);
  CHECK(m.ascent == 800 && m.descent == -200 && m.line_gap == 90 && m.has_typo && m.typo_ascent == 800);
  CHECK(m.x_height == 500 && m.cap_height == 700 && m.strikeout_size == 60 && m.strikeout_position == 300);
  CHECK(m.has_underline && m.underline_position == -100 && m.underline_thickness == 50 && !m.has_vertical);
  CHECK(m.x0 == 0 && m.y0 == -100 && m.x1 == 600 && m.y1 == 700);
  f32 adv, lsb;
  ek_ttf_hmetrics(&f, 3, &adv, &lsb);
  CHECK(adv == 650.0f && lsb == 25.0f); // the last long advance, its own bearing
  ek_ttf_hmetrics(&f, 4, &adv, &lsb);
  CHECK(adv == 0.0f && lsb == 0.0f);
  ek_ttf_outline_t o;
  CHECK(ek_ttf_outline(&f, 1, arena, &o) == EK_OK && o.count == 4);
  CHECK(o.v[0].op == EK_TTF_MOVE && o.v[1].op == EK_TTF_LINE && o.v[1].x == 300.0f && o.v[1].y == 700.0f);
  CHECK(o.v[2].x == 600.0f && o.v[2].y == 0.0f && o.v[3].op == EK_TTF_LINE && o.v[3].x == 0.0f);
  CHECK(ek_ttf_outline(&f, 2, arena, &o) == EK_OK && o.count == 4);
  CHECK(o.v[1].op == EK_TTF_QUAD && o.v[1].cx == 100.0f && o.v[1].x == 150.0f && o.v[1].y == 100.0f);
  CHECK(o.v[2].op == EK_TTF_QUAD && o.v[2].cx == 200.0f && o.v[2].x == 300.0f && o.v[2].y == 0.0f);
  CHECK(ek_ttf_outline(&f, 3, arena, &o) == EK_OK && o.count == 4);
  CHECK(o.v[0].x == 50.0f && o.v[0].y == 25.0f && o.v[1].x == 200.0f && o.v[1].y == 375.0f);
  ek_ttf_box_t box;
  CHECK(ek_ttf_glyph_box(&f, 1, &box) && box.x1 == 600.0f && box.y1 == 700.0f && !ek_ttf_glyph_box(&f, 0, &box));
  CHECK(ek_ttf_glyph_empty(&f, 0) && !ek_ttf_glyph_empty(&f, 3));
  CHECK(ek_ttf_outline(&f, 0, arena, &o) == EK_OK && o.count == 0);
  CHECK(ek_ttf_kern(&f, 1, 2) == -50 && ek_ttf_kern(&f, 2, 1) == 30 && ek_ttf_kern(&f, 1, 1) == 0);
  ek_ttf_kern_pair_t pairs[4];
  CHECK(ek_ttf_kern_table(&f, pairs, 4) == 2 && pairs[1].left == 2 && pairs[1].advance == 30);
  c8 full[32];
  CHECK(ek_ttf_name_default(&f, full, sizeof(full)) == 11 && EK_MEM_EQ(full, "Synth T\xC3\xA9st", 12));
  CHECK(ek_ttf_name_default(&f, full, 6) == 5 && EK_MEM_EQ(full, "Synth", 6)); // cut at a whole character
  sp_mem_slice_t family = ek_ttf_name(&f, 3, 1, 0x409, 1);
  CHECK(family.len == 10 && family.data[1] == 'S' && ek_ttf_name(&f, 3, 1, 0x409, 7).len == 0);
  CHECK(ek_ttf_find(file, sp_str_lit("Synth Bold"), 0) == 0 && ek_ttf_find(file, sp_str_lit("Synth"), 0) == -1);
  CHECK(ek_ttf_find(file, sp_str_lit("Synth"), EK_TTF_STYLE_BOLD) == 0);
  CHECK(ek_ttf_find(file, sp_str_lit("Synth"), EK_TTF_STYLE_ITALIC) == -1);
  sp_mem_slice_t svg = ek_ttf_svg(&f, 2);
  CHECK(svg.len == 6 && EK_MEM_EQ(svg.data, "<svg/>", 6) && ek_ttf_svg(&f, 3).len == 0);
  CHECK(ek_ttf_axes(&f, NULL, 0) == 0 && ek_ttf_named_instances(&f) == 0);
  // Every prefix of it, in a buffer of exactly that size.
  for (u64 n = 0; n <= file.len; n++) {
    ek_temp_t t = ek_temp_begin(arena);
    u8 *copy = EK_PUSH_ARRAY_NO_ZERO(arena, u8, n + (n == 0));
    EK_MEM_COPY(copy, file.data, n);
    ttf_exercise((sp_mem_slice_t){ .data = copy, .len = n }, arena);
    ek_temp_end(t);
  }
}

static void test_ttf(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0)); // scratch arenas
  test_ttf_synthetic(failures, arena);
  static const struct {
    const c8 *path;
    u64 hash; // every font in the file, at every instance
  } fonts[] = {
    { "tests/data/fonts/AdobeBlank2.ttf", 3005487896466266627ull },
    { "tests/data/fonts/AdobeVFPrototype-Subset.otf", 3304191131508834936ull },
    { "tests/data/fonts/AdobeVFPrototype_vsindex.otf", 9501621484976148651ull },
    { "tests/data/fonts/base.ttf", 11538619847073192266ull },
    { "tests/data/fonts/cff1_flex.otf", 6031400016899592897ull },
    { "tests/data/fonts/Mplus1p-Regular.660E.ttf", 5150839514028333960ull },
    { "tests/data/fonts/Roboto-Regular.abcAE.ttf", 3790571407902163559ull },
    { "tests/data/fonts/SourceSansVariable-Roman.anchor.ttf", 8606182397965238027ull },
    { "tests/data/fonts/SourceSansVariable-Roman-nohvar.ttf", 17846598562302927567ull },
    { "tests/data/fonts/TestGVARFour.ttf", 6070933895523483810ull },
    { "tests/data/fonts/TTC.ttc", 13005492503585058249ull },
    { "ek/_vendors/fonts/NotoSans-Regular.ttf", 13495509918109891303ull },
    { "ek/_vendors/fonts/latinmodern-math.otf", 12704506651151571410ull },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(fonts); i++) {
    ek_temp_t t = ek_temp_begin(arena);
    sp_mem_slice_t file;
    if (ek_platform_file_read(NULL, arena, sp_cstr_as_str(fonts[i].path), &file) != EK_OK) {
      ek_temp_end(t);
      break; // the web, or not run from the repository root
    }
    u64 h = 0xCBF29CE484222325ull;
    u32 count = ek_ttf_count(file);
    CHECK(count >= 1);
    for (u32 k = 0; k < count; k++) {
      ek_ttf_t f;
      CHECK(ek_ttf_open(&f, file, k) == EK_OK);
      ttf_digest(&f, true, arena, &h);
      ek_ttf_axis_t axes[EK_TTF_MAX_AXES];
      u32 n = ek_ttf_axes(&f, axes, EK_TTF_MAX_AXES), instances = ek_ttf_named_instances(&f);
      f32 c[EK_TTF_MAX_AXES];
      for (u32 a = 0; a < 2u * n + instances; a++) { // each axis at its ends, then the named instances
        for (u32 x = 0; x < n; x++) c[x] = axes[x].def;
        if (a < 2u * n) c[a / 2u] = a & 1u ? axes[a / 2u].max : axes[a / 2u].min;
        else CHECK(ek_ttf_named_instance(&f, a - 2u * n, c, EK_TTF_MAX_AXES, NULL));
        ek_ttf_t v = f;
        ek_ttf_set_variation(&v, c, n);
        ttf_fnv(&h, v.coords, sizeof(v.coords));
        ttf_digest(&v, false, arena, &h);
      }
    }
    if (h != fonts[i].hash) {
      EK_LOG(EK_LOG_WARN, "test", "ttf: {} hashes to {}", sp_fmt_cstr(fonts[i].path), sp_fmt_uint(h));
      CHECK(h == fonts[i].hash);
    }
    // What each font is there for.
    ek_ttf_t f;
    ek_ttf_open(&f, file, 0);
    ek_ttf_outline_t o;
    f32 adv, lsb;
    switch (i) {
    case 0: // cmap 13: every codepoint to one glyph
      CHECK(ek_ttf_glyph(&f, 'A') == 1 && ek_ttf_glyph(&f, 0x4E00) == 1 && ek_ttf_glyph(&f, 0x10FFFD) == 1);
      break;
    case 2: CHECK(f.axis_count == 2 && ek_ttf_named_instances(&f) == 8 && f.cff2.length); break;
    case 3: // variation sequences: listed, default (the cmap's glyph), absent
      CHECK(ek_ttf_glyph(&f, 0x904D) == 7 && ek_ttf_glyph_variant(&f, 0x904D, 0xE01E5) == 10);
      CHECK(ek_ttf_glyph_variant(&f, 0x904D, 0xE01E8) == 7 && ek_ttf_glyph_variant(&f, 0x904D, 0xFE00) == 0);
      break;
    case 5: CHECK(ek_ttf_glyph(&f, 0x660E) == 1); break;
    case 7: // a component placed by matching points: glyph 2's second contour starts at (334, 672)
      CHECK(ek_ttf_outline(&f, 2, arena, &o) == EK_OK && o.count > 16 && o.v[16].op == EK_TTF_MOVE);
      CHECK(o.v[16].x == 334.0f && o.v[16].y == 672.0f);
      break;
    case 8: { // no HVAR: the heaviest instance's advance from the phantom points (FreeType's too)
      ek_ttf_t v = f;
      f32 heavy = 900.0f;
      ek_ttf_set_variation(&v, &heavy, 1);
      ek_ttf_hmetrics(&f, 1, &adv, &lsb);
      CHECK(adv == 520.0f && lsb == 10.0f);
      ek_ttf_hmetrics(&v, 1, &adv, &lsb);
      CHECK(adv == 584.0f && lsb == -10.0f && v.coords[0] == 1.0f);
      break;
    }
    case 10: CHECK(count == 2 && f.glyph_count == 6); break;
    default: break;
    }
    // Every file cut short, in a buffer of exactly that size.
    u64 step = EK_MAX(file.len / 61u, 1u);
    for (u64 n = 0; n < file.len && file.len < EK_KB(64); n += step) {
      ek_temp_t c = ek_temp_begin(arena);
      u8 *copy = EK_PUSH_ARRAY_NO_ZERO(arena, u8, n + (n == 0));
      EK_MEM_COPY(copy, file.data, n);
      ttf_exercise((sp_mem_slice_t){ .data = copy, .len = n }, arena);
      ek_temp_end(c);
    }
    ek_temp_end(t);
  }
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

static void test_text(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_text_t *text = ek_text_create(arena);
  ek_font_h sans = test_font(text, arena, "ek/_vendors/fonts/NotoSans-Regular.ttf");
  ek_font_h arabic = test_font(text, arena, "ek/_vendors/fonts/NotoSansArabic-Regular.ttf");
  ek_font_h deva = test_font(text, arena, "ek/_vendors/fonts/NotoSansDevanagari-Regular.ttf");
  if (!sans.v || !arabic.v || !deva.v) {
    EK_LOG(EK_LOG_WARN, "test", "text: vendored fonts not found from here (run from the repository root); skipped");
    ek_text_destroy(text);
    ek_lane_enter(NULL);
    ek_lane_group_destroy(one);
    ek_arena_destroy(arena);
    return;
  }
  CHECK(ek_text_font_add_fallback(text, sans, arabic));
  CHECK(ek_text_font_add_fallback(text, sans, deva));
  CHECK(!ek_text_font_add_fallback(text, sans, sans));
  CHECK(!ek_text_font_alive(text, (ek_font_h){ sans.v + (1u << EK_HANDLE_INDEX_BITS) })); // stale generation

  ek_font_info_t info = ek_text_font_info(text, sans);
  CHECK(info.units_per_em == 1000.0f);
  CHECK(info.ascent > 0.9f && info.ascent < 1.2f && info.descent < -0.2f && info.descent > -0.4f);
  CHECK(info.cap_height > 0.65f && info.cap_height < 0.75f);
  CHECK(info.x_height > 0.5f && info.x_height < 0.56f);

  // 'O': two closed contours; every curve starts where the last ended.
  ek_glyph_outline_t o;
  CHECK(ek_text_glyph_outline(text, sans, ek_text_glyph_index(text, sans, 'O'), arena, &o));
  CHECK(o.contour_count == 2 && o.curve_count >= 8);
  for (u32 c = 0, begin = 0; c < o.contour_count; begin = o.contour_ends[c++]) {
    u32 end = o.contour_ends[c];
    for (u32 i = begin; i < end; i++) {
      ek_vec2_t next = o.curves[i + 1u < end ? i + 1u : begin].p0;
      CHECK(ek_absf(o.curves[i].p2.x - next.x) < 1e-6f && ek_absf(o.curves[i].p2.y - next.y) < 1e-6f);
    }
  }
  CHECK(o.bounds.x > 0.0f && o.bounds.y < 0.0f && o.bounds.height > info.cap_height && o.advance > 0.5f);
  ek_glyph_outline_t space;
  CHECK(ek_text_glyph_outline(text, sans, ek_text_glyph_index(text, sans, ' '), arena, &space));
  CHECK(space.curve_count == 0 && space.advance > 0.2f);
  ek_glyph_bitmap_t bm;
  CHECK(ek_text_raster(&o, 32.0f, 0.0f, 0.0f, arena, &bm));
  CHECK(bm.pixels && bm.width > 15 && bm.height > 20 && bm.y < -20);
  test_raster(failures, text, sans, arena);
  test_slug(failures, text, sans, arena);
  test_field(failures, text, sans, arena);

  // The atlas: one rasterization per key, blanks cost nothing, dirty rects,
  // and a full single page that empties at the next frame.
  ek_glyph_atlas_t *atlas = ek_glyph_atlas_create(arena, text, EK_ATLAS_COVERAGE);
  ek_glyph_atlas_frame(atlas, 1, 1);
  ek_atlas_glyph_t ag, ag2;
  u32 gA = ek_text_glyph_index(text, sans, 'A');
  CHECK(ek_glyph_atlas_get(atlas, sans, gA, 16.0f, 0, &ag) == EK_ATLAS_OK);
  CHECK(ek_glyph_atlas_get(atlas, sans, gA, 16.0f, 0, &ag2) == EK_ATLAS_OK);
  CHECK(ag.x == ag2.x && ag.y == ag2.y && ag.width > 5 && ag.top < -8 && ek_glyph_atlas_stats(atlas).rasterized == 1u);
  CHECK(ek_glyph_atlas_get(atlas, sans, gA, 16.0f, 2, &ag2) == EK_ATLAS_OK && ag2.x != ag.x); // another subpixel
  CHECK(ek_glyph_atlas_get(atlas, sans, ek_text_glyph_index(text, sans, ' '), 16.0f, 0, &ag2) == EK_ATLAS_BLANK);
  ek_rect_t dirty;
  const u8 *page_px;
  CHECK(ek_glyph_atlas_take_dirty(atlas, 0, &dirty, &page_px) && dirty.width >= (f32)ag.width);
  CHECK(page_px[(u64)(ag.y + ag.height / 2u) * EK_ATLAS_PAGE_SIZE + ag.x + ag.width / 2u] > 0 ||
        page_px[(u64)(ag.y + ag.height - 1u) * EK_ATLAS_PAGE_SIZE + ag.x] > 0);
  CHECK(!ek_glyph_atlas_take_dirty(atlas, 0, &dirty, &page_px));
  ek_atlas_result_t res = EK_ATLAS_OK;
  for (u32 size = 40; size < 200 && res == EK_ATLAS_OK; size++) {
    for (u32 c = 'A'; c <= 'Z' && res == EK_ATLAS_OK; c++) {
      res = ek_glyph_atlas_get(atlas, sans, ek_text_glyph_index(text, sans, c), (f32)size, 0, &ag2);
    }
  }
  CHECK(res == EK_ATLAS_FULL && ek_glyph_atlas_pages_used(atlas) == 1u);
  ek_glyph_atlas_frame(atlas, 2, 1);
  CHECK(ek_glyph_atlas_stats(atlas).evictions == 1u);
  CHECK(ek_glyph_atlas_get(atlas, sans, gA, 16.0f, 0, &ag2) == EK_ATLAS_OK);
  CHECK(ek_glyph_atlas_take_dirty(atlas, 0, &dirty, &page_px) && dirty.width == (f32)EK_ATLAS_PAGE_SIZE);

  // Kerning: "AV" is narrower shaped than the two advances.
  ek_shaped_t s;
  f32 w = 0.0f;
  CHECK(ek_text_shape(text, sans, sp_str_lit("AV"), EK_TEXT_DIR_AUTO, &s));
  CHECK(shaped_width_count(&s, &w) == 2);
  f32 plain = 0.0f;
  for (u32 i = 0; i < 2; i++) {
    ek_glyph_outline_t g;
    ek_text_glyph_outline(text, sans, s.glyphs[i].glyph, arena, &g);
    plain += g.advance;
  }
  CHECK(w < plain - 0.02f);
  // A ligature: "fi" is one glyph covering both characters.
  CHECK(ek_text_shape(text, sans, sp_str_lit("fi"), EK_TEXT_DIR_AUTO, &s));
  CHECK(s.glyph_count == 1 && s.glyphs[0].cluster == 0);
  // Features: no kerning, no ligatures, both, then the defaults again (each cached apart); figures of one width.
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("AV"), EK_TEXT_DIR_AUTO, sp_str_lit("-kern"), &s));
  CHECK(shaped_width_count(&s, &w) == 2 && ek_absf(w - plain) < 1e-4f);
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("fi"), EK_TEXT_DIR_AUTO, sp_str_lit("-liga"), &s));
  CHECK(s.glyph_count == 2);
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("AVfi"), EK_TEXT_DIR_AUTO, sp_str_lit("-liga, kern=0"), &s));
  CHECK(shaped_width_count(&s, &w) == 4 && s.glyph_count == 4);
  f32 unkerned = w;
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("AVfi"), EK_TEXT_DIR_AUTO, sp_str_lit("-liga"), &s));
  CHECK(shaped_width_count(&s, &w) == 4 && w < unkerned - 0.02f);
  CHECK(ek_text_shape(text, sans, sp_str_lit("fi"), EK_TEXT_DIR_AUTO, &s) && s.glyph_count == 1);
  f32 w1 = 0.0f, w8 = 0.0f;
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("1111"), EK_TEXT_DIR_AUTO, sp_str_lit("tnum"), &s) && shaped_width_count(&s, &w1) == 4);
  CHECK(ek_text_shape_pro(text, sans, sp_str_lit("8888"), EK_TEXT_DIR_AUTO, sp_str_lit("tnum"), &s) && shaped_width_count(&s, &w8) == 4);
  CHECK(ek_absf(w1 - w8) < 1e-4f);
  ek_text_feature_t fe[EK_TEXT_MAX_FEATURES];
  CHECK(ek_text_features(sp_str_lit("tnum,-liga +kern ss01=2"), fe) == 4);
  CHECK(fe[0].tag == ('t' | 'n' << 8 | 'u' << 16 | 'm' << 24) && fe[0].value == 1 && fe[1].value == 0 && fe[2].value == 1 && fe[3].value == 2);
  CHECK(ek_text_features(sp_str_lit("no tnumx, ss01=, ss02=x -,,= ab=1 liga=12345"), fe) == 0); // none of them is one
  CHECK(ek_text_features(sp_str_lit("aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm nnnn oooo pppp qqqq rrrr"), fe) == EK_TEXT_MAX_FEATURES);
  // One-line labels are laid out on a path of their own: as the general one (here through a wrap width never reached).
  const char *labels[] = { "hello world", "AV fi", " leading and trailing  ", "x", "   ", "a\tb", "caf\xC3\xA9 \xE2\x80\xA6", "" };
  for (u32 i = 0; i < EK_ARRAY_COUNT(labels); i++) {
    ek_layout_t one_line, general;
    CHECK(ek_text_shape(text, sans, sp_cstr_as_str(labels[i]), EK_TEXT_DIR_AUTO, &s));
    ek_text_layout(text, &s, &(ek_layout_desc_t){ .spacing = 0.05f }, arena, &one_line);
    ek_text_layout(text, &s, &(ek_layout_desc_t){ .spacing = 0.05f, .wrap = 1e6f }, arena, &general);
    CHECK(one_line.glyph_count == general.glyph_count && one_line.line_count == general.line_count && one_line.height == general.height);
    CHECK(one_line.ascent == general.ascent && one_line.line_height == general.line_height && one_line.lines[0].width == general.lines[0].width);
    CHECK(one_line.width == general.lines[0].width && one_line.lines[0].text_end == general.lines[0].text_end);
    for (u32 k = 0; k < one_line.glyph_count && k < general.glyph_count; k++) {
      const ek_placed_glyph_t *p = &one_line.glyphs[k], *q = &general.glyphs[k];
      CHECK(p->x == q->x && p->y == q->y && p->glyph == q->glyph && p->font == q->font && p->flags == q->flags && p->cluster == q->cluster);
    }
  }
  // Break opportunities: before "world", not inside it.
  CHECK(ek_text_shape(text, sans, sp_str_lit("hello world"), EK_TEXT_DIR_AUTO, &s));
  CHECK(s.glyph_count == 11 && s.run_count == 1 && !s.runs[0].rtl);
  CHECK((s.glyphs[6].flags & EK_SHAPED_BREAK) && !(s.glyphs[7].flags & EK_SHAPED_BREAK));
  CHECK((s.glyphs[5].flags & EK_SHAPED_SPACE) && s.glyphs[6].cluster == 6);
  // Arabic, through the fallback: one right-to-left run, joined forms.
  sp_str_t salam = sp_cstr_as_str("\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85");
  CHECK(ek_text_shape(text, sans, salam, EK_TEXT_DIR_AUTO, &s));
  CHECK(s.run_count == 1 && s.runs[0].rtl && s.runs[0].paragraph_rtl && s.glyph_count == 4);
  CHECK(s.glyphs[0].font == 1 && s.glyphs[3].cluster == 0); // reversed: the first letter is on the right
  CHECK(s.glyphs[3].glyph != ek_text_glyph_index(text, arabic, 0x0633u)); // initial form, not isolated
  // Devanagari: the i matra (second character) is drawn before the consonant.
  CHECK(ek_text_shape(text, sans, sp_cstr_as_str("\xe0\xa4\x95\xe0\xa4\xbf"), EK_TEXT_DIR_AUTO, &s));
  CHECK(s.glyph_count == 2 && s.glyphs[0].font == 2 && s.glyphs[0].cluster == 3 && s.glyphs[1].cluster == 0);

  // Bidi on one line: abc, then the Arabic word right to left, then def.
  ek_layout_t lay;
  sp_str_t mixed = sp_cstr_as_str("abc \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 def");
  CHECK(ek_text_shape(text, sans, mixed, EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){0}, arena, &lay);
  CHECK(lay.line_count == 1 && lay.glyph_count == 10);
  if (lay.glyph_count == 10) {
    u32 want[10] = { 0, 1, 2, 10, 8, 6, 4, 13, 14, 15 }; // bytes: Arabic letters are 2 each
    for (u32 i = 0; i < 10; i++) CHECK(lay.glyphs[i].cluster == want[i]);
    for (u32 i = 1; i < 10; i++) CHECK(lay.glyphs[i].x > lay.glyphs[i - 1].x);
  }
  // A right-to-left paragraph starts at the right.
  CHECK(ek_text_shape(text, sans, salam, EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){ .wrap = 10.0f }, arena, &lay);
  CHECK(lay.line_count == 1 && lay.lines[0].x > 5.0f && ek_absf(lay.lines[0].x + lay.lines[0].width - 10.0f) < 1e-4f);

  // Wrapping: the width of "aaa bbb" fits two words; the third goes down.
  CHECK(ek_text_shape(text, sans, sp_str_lit("aaa bbb"), EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){0}, arena, &lay);
  f32 two = lay.width;
  CHECK(ek_text_shape(text, sans, sp_str_lit("aaa bbb ccc"), EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){ .wrap = two + 0.01f }, arena, &lay);
  CHECK(lay.line_count == 2 && lay.lines[1].text_start == 8 && lay.lines[1].count == 3);
  CHECK(ek_absf(lay.lines[0].width - two) < 1e-4f && lay.lines[1].baseline == lay.line_height);
  CHECK(lay.glyphs[lay.lines[1].first].x == 0.0f);
  ek_text_layout(text, &s, &(ek_layout_desc_t){ .wrap = two + 0.01f, .align = EK_TEXT_ALIGN_RIGHT }, arena, &lay);
  CHECK(ek_absf(lay.lines[1].x + lay.lines[1].width - (two + 0.01f)) < 1e-4f);
  // A word longer than the line breaks inside it.
  ek_text_layout(text, &s, &(ek_layout_desc_t){ .wrap = 0.3f }, arena, &lay);
  CHECK(lay.line_count >= 6);
  // Newlines: two lines, and an empty last one after a final newline.
  CHECK(ek_text_shape(text, sans, sp_str_lit("a\nb"), EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){0}, arena, &lay);
  CHECK(lay.line_count == 2 && lay.glyph_count == 2 && lay.lines[1].text_start == 2);
  CHECK(ek_text_shape(text, sans, sp_str_lit("a\n"), EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){0}, arena, &lay);
  CHECK(lay.line_count == 2 && lay.glyph_count == 1);
  CHECK(ek_text_shape(text, sans, sp_str_lit(""), EK_TEXT_DIR_AUTO, &s));
  ek_text_layout(text, &s, &(ek_layout_desc_t){0}, arena, &lay);
  CHECK(lay.line_count == 1 && lay.glyph_count == 0 && lay.width == 0.0f && lay.height > 1.0f);

  // The cache: the second shape of a string is a hit with the same glyphs.
  ek_text_cache_stats_t before = ek_text_cache_stats(text);
  CHECK(ek_text_shape(text, sans, sp_str_lit("cached string"), EK_TEXT_DIR_AUTO, &s));
  u64 first = sp_hash_bytes(s.glyphs, (u64)s.glyph_count * sizeof(ek_shaped_glyph_t), 0);
  CHECK(ek_text_shape(text, sans, sp_str_lit("cached string"), EK_TEXT_DIR_AUTO, &s));
  ek_text_cache_stats_t after = ek_text_cache_stats(text);
  CHECK(after.misses == before.misses + 1u && after.hits == before.hits + 1u);
  CHECK(first == sp_hash_bytes(s.glyphs, (u64)s.glyph_count * sizeof(ek_shaped_glyph_t), 0));
  // Many distinct strings: the ring wraps, results stay right.
  c8 buf[64];
  for (u32 i = 0; i < 20000; i++) {
    sp_str_t str = sp_fmt_buf(buf, sizeof(buf), "string number {} of many", sp_fmt_uint(i)).value;
    if (!ek_text_shape(text, sans, str, EK_TEXT_DIR_AUTO, &s) || s.glyph_count != str.len) {
      CHECK(false);
      break;
    }
  }
  CHECK(ek_text_cache_stats(text).evictions > 0);
  u64 lane0 = text_shape_hash(text, sans);
  CHECK(lane0 != 0);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);

  // The same glyphs on every lane, shaped at once (TSan: fonts are shared).
  text_lane_test_t *lt = EK_PUSH(arena, text_lane_test_t);
  lt->text = text;
  lt->sans = sans;
  lt->atlas = ek_glyph_atlas_create(arena, text, EK_ATLAS_COVERAGE);
  lt->field = ek_glyph_atlas_create(arena, text, EK_ATLAS_MTSDF);
  lt->slug = ek_slug_store_create(arena, text, EK_MB(4));
  ek_glyph_atlas_frame(lt->atlas, 1, EK_ATLAS_MAX_PAGES);
  ek_glyph_atlas_frame(lt->field, 1, EK_ATLAS_MAX_PAGES);
  ek_lane_group_t *group = ek_lane_group_create(arena, 4);
  u32 lanes = ek_lane_group_start(group, text_lane_body, lt);
  text_lane_body(lt);
  ek_lane_group_join(group);
  ek_lane_group_destroy(group);
  for (u32 i = 0; i < lanes; i++) CHECK(lt->hashes[i] == lane0);
  for (u32 i = 1; i < lanes; i++) CHECK(lt->glyph_hashes[i] == lt->glyph_hashes[0]);
  CHECK(ek_glyph_atlas_stats(lt->atlas).rasterized >= 94u * 4u);

  ek_text_font_unload(text, deva);
  CHECK(!ek_text_font_alive(text, deva));
  ek_font_h chain[1 + EK_TEXT_MAX_FALLBACKS];
  CHECK(ek_text_font_chain(text, sans, chain) == 2);
  ek_text_destroy(text);
  ek_arena_destroy(arena);
}

#if defined(EK_PLATFORM_WEB) && defined(__wasm_atomics__)
// For tests/wasm_threads/run_tests.mjs --crash: lane 1 traps while lane 0
// waits for it at a barrier. Lane 0 must fail (trap) instead of spinning
// forever: the worker's JS publishes the crash and the main thread's wait sees it.
static void crash_lane_body(void *arg) {
  (void)arg;
  if (ek_lane_idx() == 1) __builtin_trap();
  ek_lane_sync();
}

__attribute__((export_name("ek_test_crash"))) void ek_test_crash(void);
void ek_test_crash(void) {
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  ek_lane_group_t *group = ek_lane_group_create(arena, 2);
  ek_lane_group_start(group, crash_lane_body, NULL);
  crash_lane_body(NULL); // lane 0: never returns
}
#endif

#define PATH_IS(got, want) CHECK(sp_str_equal((got), sp_str_lit(want)))

static void test_paths(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  sp_str_t hero = sp_str_lit("data/hero.png");
  PATH_IS(ek_path_name(hero), "hero.png");
  PATH_IS(ek_path_stem(hero), "hero");
  PATH_IS(ek_path_ext(hero), ".png");
  PATH_IS(ek_path_parent(hero), "data");
  PATH_IS(ek_path_ext(sp_str_lit("archive.tar.gz")), ".gz");
  PATH_IS(ek_path_stem(sp_str_lit("archive.tar.gz")), "archive.tar");
  PATH_IS(ek_path_ext(sp_str_lit(".bashrc")), "");
  PATH_IS(ek_path_stem(sp_str_lit("dir.d/.bashrc")), ".bashrc");
  PATH_IS(ek_path_ext(sp_str_lit("dir.d/file")), "");
  PATH_IS(ek_path_name(sp_str_lit("a/b/")), "b");
  PATH_IS(ek_path_parent(sp_str_lit("a/b/")), "a");
  PATH_IS(ek_path_parent(sp_str_lit("a//b")), "a");
  PATH_IS(ek_path_parent(sp_str_lit("/x")), "/");
  PATH_IS(ek_path_parent(sp_str_lit("/")), "/");
  PATH_IS(ek_path_parent(sp_str_lit("x")), "");
  PATH_IS(ek_path_parent(sp_str_lit("C:\\games\\save.dat")), "C:\\games");
  PATH_IS(ek_path_parent(sp_str_lit("C:\\save.dat")), "C:\\");
  PATH_IS(ek_path_name(sp_str_lit("C:\\games\\save.dat")), "save.dat");
  PATH_IS(ek_path_parent(sp_str_lit("\\\\server\\share\\x")), "\\\\server\\share\\");
  CHECK(ek_path_has_ext(hero, sp_str_lit(".PNG")) && !ek_path_has_ext(hero, sp_str_lit(".jpg")));
  CHECK(!ek_path_has_ext(sp_str_lit("png"), sp_str_lit(".png")));
  CHECK(ek_path_is_absolute(sp_str_lit("/x")) && ek_path_is_absolute(sp_str_lit("C:/x")) &&
        ek_path_is_absolute(sp_str_lit("\\\\s\\h")) && !ek_path_is_absolute(sp_str_lit("C:x")) &&
        !ek_path_is_absolute(sp_str_lit("x/y")) && !ek_path_is_absolute(sp_str_lit("")));
  PATH_IS(ek_path_join(arena, sp_str_lit("a"), sp_str_lit("b")), "a/b");
  PATH_IS(ek_path_join(arena, sp_str_lit("a/"), sp_str_lit("b")), "a/b");
  PATH_IS(ek_path_join(arena, sp_str_lit("a"), sp_str_lit("/b")), "/b");
  PATH_IS(ek_path_join(arena, sp_str_lit(""), sp_str_lit("b")), "b");
  PATH_IS(ek_path_join(arena, sp_str_lit("/"), sp_str_lit("b")), "/b");
  PATH_IS(ek_path_join(arena, sp_str_lit("C:"), sp_str_lit("b")), "C:b");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("a/./b/../c//d/")), "a/c/d");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("../a/../../b")), "../../b");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("/../a/..")), "/");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("C:\\a\\..\\b")), "C:/b");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("")), ".");
  PATH_IS(ek_path_normalize(arena, sp_str_lit("a/..")), ".");
  // Save names.
  CHECK(ek_path_is_portable_name(sp_str_lit("slot1")) && ek_path_is_portable_name(sp_str_lit("Partie 2.sav")));
  CHECK(ek_path_is_portable_name(sp_str_lit("sauvegarde-été")));
  const char *bad[] = { "", ".hidden", " lead", "trail.", "trail ", "a/b", "a\\b", "c:x", "what?", "con", "CON.txt",
                        "nul", "Com1", "lpt9.dat", "x\x01" };
  for (u32 i = 0; i < EK_ARRAY_COUNT(bad); i++) CHECK(!ek_path_is_portable_name(sp_cstr_as_str(bad[i])));
  CHECK(ek_path_is_portable_name(sp_str_lit("com10")) && ek_path_is_portable_name(sp_str_lit("console")));
  ek_arena_destroy(arena);
}

// The file system calls on this machine (desktop; Wine for Win32), in out/fs_test.
static void test_files(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(4));
  sp_str_t cwd = {0};
  if (ek_platform_working_dir(NULL, arena, &cwd) == EK_ERR_UNSUPPORTED) { // the web: no file system
    ek_arena_destroy(arena);
    return;
  }
  sp_str_t root = sp_str_lit("out/fs_test");
  sp_str_t sub = sp_str_lit("out/fs_test/a/b/c");
  sp_str_t file = sp_str_lit("out/fs_test/a/save.dat");
  sp_str_t moved = sp_str_lit("out/fs_test/a/b/moved.dat");
  // Leftovers from a failed run.
  ek_platform_file_delete(NULL, arena, moved);
  ek_platform_file_delete(NULL, arena, file);
  ek_platform_file_delete(NULL, arena, sub);
  CHECK(ek_platform_dir_create(NULL, arena, sub) == EK_OK);
  CHECK(ek_platform_dir_create(NULL, arena, sub) == EK_OK); // again: fine
  ek_file_info_t info;
  CHECK(ek_platform_file_info(NULL, arena, sub, &info) == EK_OK && info.is_dir);
  CHECK(ek_platform_file_info(NULL, arena, file, &info) == EK_ERR_NOT_FOUND);

  sp_mem_slice_t first = { .data = (u8 *)"first version", .len = 13 };
  sp_mem_slice_t second = { .data = (u8 *)"the second, longer version", .len = 26 };
  CHECK(ek_platform_file_write_atomic(NULL, arena, file, first) == EK_OK);
  CHECK(ek_platform_file_write_atomic(NULL, arena, file, second) == EK_OK); // replaces
  sp_mem_slice_t back = {0};
  CHECK(ek_platform_file_read(NULL, arena, file, &back) == EK_OK && back.len == 26 &&
        sp_mem_is_equal(back.data, second.data, 26));
  CHECK(ek_platform_file_info(NULL, arena, file, &info) == EK_OK && !info.is_dir && info.size == 26 &&
        info.modified > 1700000000 && sp_str_equal(info.name, sp_str_lit("save.dat")));
  CHECK(ek_platform_dir_create(NULL, arena, file) == EK_ERR_INVALID_ARGUMENT); // a file is in the way

  // The listing: the file and the directory, no temporaries left behind.
  ek_file_info_t *list = NULL;
  u32 count = 0;
  CHECK(ek_platform_dir_list(NULL, arena, sp_str_lit("out/fs_test/a"), &list, &count) == EK_OK && count == 2);
  bool saw_file = false, saw_dir = false;
  for (u32 i = 0; i < count; i++) {
    saw_file = saw_file || (sp_str_equal(list[i].name, sp_str_lit("save.dat")) && list[i].size == 26 && !list[i].is_dir);
    saw_dir = saw_dir || (sp_str_equal(list[i].name, sp_str_lit("b")) && list[i].is_dir);
  }
  CHECK(saw_file && saw_dir);
  CHECK(ek_platform_dir_list(NULL, arena, sp_str_lit("out/fs_test/nope"), &list, &count) == EK_ERR_NOT_FOUND);

  // Rename over an existing file, then delete everything.
  CHECK(ek_platform_file_write_atomic(NULL, arena, moved, first) == EK_OK);
  CHECK(ek_platform_file_rename(NULL, arena, file, moved) == EK_OK);
  CHECK(ek_platform_file_read(NULL, arena, moved, &back) == EK_OK && back.len == 26);
  CHECK(ek_platform_file_info(NULL, arena, file, &info) == EK_ERR_NOT_FOUND);
  CHECK(ek_platform_file_delete(NULL, arena, sp_str_lit("out/fs_test/a/b")) != EK_OK); // not empty
  CHECK(ek_platform_file_delete(NULL, arena, moved) == EK_OK);
  CHECK(ek_platform_file_delete(NULL, arena, moved) == EK_ERR_NOT_FOUND);
  CHECK(ek_platform_file_delete(NULL, arena, sub) == EK_OK);
  CHECK(ek_platform_file_delete(NULL, arena, sp_str_lit("out/fs_test/a/b")) == EK_OK);
  CHECK(ek_platform_file_delete(NULL, arena, sp_str_lit("out/fs_test/a")) == EK_OK);
  CHECK(ek_platform_file_delete(NULL, arena, root) == EK_OK);
  CHECK(ek_path_is_absolute(cwd));
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// Audio: decoders and the mixer, offline.

static ek_mix_cmd_t audio_play(u32 slot, const ek_audio_sound_t *sound, ek_mix_play_t params) {
  if (params.gain == 0.0f) params.gain = 1.0f;
  if (params.pitch == 0.0f) params.pitch = 1.0f;
  return (ek_mix_cmd_t){ .op = EK_MIX_PLAY, .source = EK_MIX_SOURCE_SOUND, .slot = (u16)slot, .handle = slot + 100u,
                         .play = { .sound = sound, .params = params } };
}

static void audio_send(ek_mixer_t *m, ek_mix_cmd_t c) {
  ek_mixer_push(m, &c);
  ek_mixer_publish(m);
}

static bool audio_near(f32 a, f32 b, f32 eps) {
  return ek_absf(a - b) <= eps;
}

static void audio_const_fn(void *user, f32 *frames, u32 count, u32 rate) {
  (void)rate;
  f32 v = *(const f32 *)user;
  for (u32 i = 0; i < count * 2; i++) frames[i] = v;
}

static void test_audio_codecs(u32 *failures, ek_arena_t *arena) {
  // WAV: our writer, dr_wav's reader.
  s16 ramp[2000];
  for (u32 i = 0; i < 2000; i++) ramp[i] = (s16)((s32)i * 31 - 30000);
  sp_mem_slice_t wav = ek_wav_encode(arena, ramp, 1000, 2, 22050);
  ek_audio_info_t info;
  s16 *pcm = NULL;
  CHECK(ek_wav_decode(arena, arena, wav, &info, &pcm) == EK_OK);
  CHECK(info.channels == 2 && info.rate == 22050 && info.frames == 1000);
  CHECK(pcm && EK_MEM_EQ(pcm, ramp, sizeof(ramp)));
  CHECK(ek_wav_decode(arena, arena, (sp_mem_slice_t){ .data = wav.data, .len = 20 }, &info, &pcm) != EK_OK);

  // QOA: encode a stereo signal over three frames and a bit, decode it whole
  // and in pieces (the pieces are what lanes decode in parallel).
  u64 n = EK_QOA_FRAME * 3 + 777;
  s16 *src = ek_arena_push(arena, n * 2 * sizeof(s16), 16);
  for (u64 i = 0; i < n; i++) {
    src[i * 2] = (s16)(12000.0f * ek_sinf((f32)i * 0.0627f));
    src[i * 2 + 1] = (s16)(9000.0f * ek_sinf((f32)i * 0.0191f));
  }
  sp_mem_slice_t qoa = ek_qoa_encode(arena, src, n, 2, 44100);
  CHECK(qoa.len > 8);
  CHECK(ek_qoa_info(qoa, &info) == EK_OK && info.channels == 2 && info.rate == 44100 && info.frames == n);
  CHECK(ek_qoa_frame_count(&info) == 4);
  s16 *whole = ek_arena_push(arena, (u64)4 * EK_QOA_FRAME * 2 * sizeof(s16), 16);
  s16 *parts = ek_arena_push(arena, (u64)4 * EK_QOA_FRAME * 2 * sizeof(s16), 16);
  CHECK(ek_qoa_decode_frames(qoa, &info, 0, 4, whole) == EK_OK);
  CHECK(ek_qoa_decode_frames(qoa, &info, 0, 1, parts) == EK_OK);
  CHECK(ek_qoa_decode_frames(qoa, &info, 1, 3, parts + EK_QOA_FRAME * 2) == EK_OK);
  CHECK(EK_MEM_EQ(whole, parts, n * 2 * sizeof(s16)));
  f64 err = 0, sig = 0;
  for (u64 i = 0; i < n * 2; i++) {
    f64 d = (f64)whole[i] - (f64)src[i];
    err += d * d;
    sig += (f64)src[i] * (f64)src[i];
  }
  CHECK(sig > 1000.0 * err); // better than 30 dB
  CHECK(ek_qoa_decode_frames(qoa, &info, 4, 1, parts) != EK_OK);

  // The streaming decoder reads QOA across frame edges and seeks.
  ek_audio_sound_t qs = { .codec = EK_AUDIO_QOA, .info = info, .file = qoa };
  ek_audio_decoder_t dec = { .qoa_samples = ek_arena_push(arena, EK_QOA_FRAME * 2 * sizeof(s16), 16) };
  CHECK(ek_audio_decoder_start(&dec, &qs));
  s16 got[3000 * 2];
  CHECK(ek_audio_decoder_seek(&dec, EK_QOA_FRAME - 1000));
  CHECK(ek_audio_decoder_read(&dec, got, 3000) == 3000);
  CHECK(EK_MEM_EQ(got, whole + (EK_QOA_FRAME - 1000) * 2, sizeof(got)));
  CHECK(ek_audio_decoder_seek(&dec, n - 10) && ek_audio_decoder_read(&dec, got, 3000) == 10);

  // Vorbis: a 1.5 s stereo tone made by ffmpeg (440 Hz left, 660 Hz right).
  sp_mem_slice_t ogg;
  if (ek_platform_file_read(NULL, arena, sp_str_lit("tests/data/tone.ogg"), &ogg) != EK_OK) return; // the web
  u32 memory = 0;
  CHECK(ek_vorbis_info(ogg, arena, &info, &memory) == EK_OK);
  CHECK(info.channels == 2 && info.rate == 44100 && info.frames == 66150);
  CHECK(memory > 0 && memory <= EK_AUDIO_DECODER_MEMORY);
  void *mem = ek_arena_push(arena, memory, 16);
  void *v = ek_vorbis_open(ogg, mem, memory); // exactly what info said is enough
  CHECK(v != NULL);
  if (!v) return;
  s16 *all = ek_arena_push(arena, info.frames * 2 * sizeof(s16), 16);
  CHECK(ek_vorbis_read(v, all, (u32)info.frames + 100, 2) == info.frames);
  // Sample-accurate seeks: what lanes rely on to decode one file in pieces.
  CHECK(ek_vorbis_seek(v, 30000));
  CHECK(ek_vorbis_read(v, got, 3000, 2) == 3000);
  CHECK(EK_MEM_EQ(got, all + 30000 * 2, sizeof(got)));
  // The left channel is 440 Hz: about 100 zero crossings in the first 0.5 s
  // after the encoder's start-up.
  u32 crossings = 0;
  for (u32 i = 4410; i < 4410 + 22050; i++) crossings += (all[i * 2] < 0) != (all[(i + 1) * 2] < 0);
  CHECK(crossings >= 436 && crossings <= 444);
  CHECK(ek_vorbis_open((sp_mem_slice_t){ .data = ogg.data, .len = 100 }, mem, memory) == NULL);
  CHECK(ek_vorbis_open(ogg, mem, 1024) == NULL); // too little memory: fails, never writes past it
}

// SNR of got against want, dB.
static f32 audio_snr(const s16 *want, const s16 *got, u64 n) {
  f64 sig = 1e-9, err = 1e-9;
  for (u64 i = 0; i < n; i++) {
    f64 d = (f64)want[i] - (f64)got[i];
    sig += (f64)want[i] * (f64)want[i];
    err += d * d;
  }
  return 3.0103f * (ek_log2f((f32)(sig * 1e-9)) - ek_log2f((f32)(err * 1e-9)));
}

// MP3: what our encoder writes, dr_mp3 reads back with the same length, in place, and close, at every rate, for
// one and two channels, constant and variable rates, tones, noise, attacks, silence and full-scale squares.
static void test_mp3(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(512)), *scratch = ek_arena_create(EK_MB(512));
  const u32 rates[] = { 44100, 48000, 32000, 22050, 24000, 16000, 11025, 12000, 8000 };
  for (u32 r = 0; r < EK_ARRAY_COUNT(rates); r++) {
    for (u32 kind = 0; kind < 4u; kind++) {
      ek_temp_t temp = ek_temp_begin(arena);
      u32 ch = 1u + (kind & 1u), kbps = (rates[r] >= 32000 ? 128u : rates[r] >= 16000 ? 64u : 32u) * ch;
      u64 n = rates[r] / 2u + 777u * kind; // not a whole number of frames
      s16 *src = ek_arena_push(arena, n * ch * sizeof(s16), 16);
      for (u64 i = 0; i < n; i++) {
        f32 t = (f32)i / (f32)rates[r];
        for (u32 c = 0; c < ch; c++) {
          src[i * ch + c] = (s16)(9000.0f * ek_sinf(2764.6f * t * (c ? 1.5f : 1.0f)) + 4000.0f * ek_sinf(8293.8f * t) + 2000.0f * ek_hash_rand_f32(7, i / 2u));
        }
      }
      sp_mem_slice_t mp3 = ek_mp3_encode(arena, scratch, src, n, ch, rates[r], &(ek_mp3_desc_t){ .kbps = kbps, .vbr = kind >= 2u });
      ek_audio_info_t info;
      CHECK(mp3.len > 100 && ek_mp3_is(mp3));
      CHECK(ek_mp3_info(scratch, mp3, &info) == EK_OK && info.channels == ch && info.rate == rates[r] && info.frames == n);
      s16 *back = ek_arena_push(arena, (n + 2000) * ch * sizeof(s16), 16);
      void *d = ek_mp3_open(mp3, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
      CHECK(d && ek_mp3_read(d, back, (u32)n + 2000u) == n); // gapless: exactly as long
      f32 snr = audio_snr(src, back, n * ch);
      if (snr < 12.0f) EK_LOG(EK_LOG_ERROR, "test", "mp3 {} Hz kind {}: {} dB", sp_fmt_uint(rates[r]), sp_fmt_uint(kind), sp_fmt_float((f64)snr));
      CHECK(snr >= 12.0f);
      ek_temp_end(temp);
    }
  }
  // Attacks, silence, full-scale squares, starved: nothing breaks, and the file's size is what its rate says.
  u64 n = 44100;
  s16 *src = ek_arena_push(arena, n * 2 * sizeof(s16), 16);
  for (u32 kind = 0; kind < 4u; kind++) {
    for (u64 i = 0; i < n * 2; i++) {
      u64 t = i / 2u;
      f32 env = ek_exp2f(-(f32)(t % 9000u) / 180.0f);
      src[i] = kind == 0 ? (s16)(28000.0f * env * (ek_hash_rand_f32(3, i) * 2.0f - 1.0f)) : kind == 1 ? 0 : kind == 2 ? ((t / 60u) & 1u ? 32767 : -32768) : (s16)(t < 22050 ? 0 : 20000);
    }
    const u32 kbps[] = { 32, 128, 320 };
    for (u32 k = 0; k < 6u; k++) {
      ek_temp_t temp = ek_temp_begin(arena);
      sp_mem_slice_t mp3 = ek_mp3_encode(arena, scratch, src, n, 2, 44100, &(ek_mp3_desc_t){ .kbps = kbps[k % 3u], .vbr = k >= 3u });
      ek_audio_info_t info;
      CHECK(mp3.len && ek_mp3_info(scratch, mp3, &info) == EK_OK && info.frames == n);
      u64 want = (u64)kbps[k % 3u] * 125u;
      if (k < 3u) CHECK(mp3.len > want && mp3.len < want + want / 16u + 2000u); // one second, and the ends
      s16 *back = ek_arena_push(arena, n * 2 * sizeof(s16), 16);
      void *d = ek_mp3_open(mp3, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
      CHECK(d && ek_mp3_read(d, back, (u32)n) == n);
      if (kind == 1) CHECK(audio_snr(src, back, n * 2) == 0.0f); // silence stays silence
      if (kind == 0 && k) { // before an attack it is quiet: short blocks keep its noise close
        f64 loud = 0, before = 0;
        for (u64 i = 0; i < 800u; i++) {
          f64 a = (f64)back[(27000u + i) * 2u], b = (f64)back[(27000u - 1400u + i) * 2u];
          loud += a * a;
          before += b * b;
        }
        CHECK(before < loud * 1e-3);
      }
      ek_temp_end(temp);
    }
  }
  // The streaming decoder: pieces and seeks (with a table and without) give what reading straight through gives.
  for (u64 i = 0; i < n; i++) {
    src[i * 2] = (s16)(12000.0f * ek_sinf((f32)i * 0.0627f));
    src[i * 2 + 1] = (s16)(9000.0f * ek_sinf((f32)i * 0.0191f));
  }
  sp_mem_slice_t mp3 = ek_mp3_encode(arena, scratch, src, n, 2, 44100, NULL);
  ek_audio_info_t info = {0};
  CHECK(ek_mp3_info(scratch, mp3, &info) == EK_OK);
  s16 *whole = ek_arena_push(arena, n * 2 * sizeof(s16), 16), got[3000 * 2];
  void *straight = ek_mp3_open(mp3, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
  CHECK(straight && ek_mp3_read(straight, whole, (u32)n) == n);
  CHECK(audio_snr(src, whole, n * 2) > 30.0f);
  for (u32 table = 0; table < 2u; table++) {
    ek_audio_sound_t ms = { .codec = EK_AUDIO_MP3, .info = info, .file = mp3 };
    if (table) ms.table = ek_mp3_seek_table(arena, scratch, mp3, 8);
    CHECK(!table || ms.table.count > 1u);
    ek_audio_decoder_t dec = { .mem = ek_arena_push(arena, EK_AUDIO_DECODER_MEMORY, 16) };
    CHECK(ek_audio_decoder_start(&dec, &ms));
    const u64 seeks[] = { 30000, 5, 0, 1151, 41000, 20000 };
    for (u32 i = 0; i < EK_ARRAY_COUNT(seeks); i++) {
      CHECK(ek_audio_decoder_seek(&dec, seeks[i]) && ek_audio_decoder_read(&dec, got, 3000) == 3000);
      CHECK(EK_MEM_EQ(got, whole + seeks[i] * 2, sizeof(got)));
    }
    CHECK(ek_audio_decoder_seek(&dec, n - 10) && ek_audio_decoder_read(&dec, got, 3000) == 10);
  }
  // The same file on every platform, from encoder and decoder both.
  u32 crc_file = ek_crc32(0, mp3.data, mp3.len), crc_pcm = ek_crc32(0, whole, n * 2 * sizeof(s16));
  if (crc_file != 2881002663u || crc_pcm != 3186777636u) {
    EK_LOG(EK_LOG_ERROR, "test", "mp3: crc {} and {}", sp_fmt_uint(crc_file), sp_fmt_uint(crc_pcm));
  }
  CHECK(crc_file == 2881002663u && crc_pcm == 3186777636u); // the encoder changed? listen, then put the new ones here
  // Rates it doesn't have are resampled; the same input gives the same bytes; junk and nothing are refused.
  sp_mem_slice_t odd = ek_pcm_encode(arena, scratch, src, n, 2, 37800, &(ek_audio_encode_t){ .format = EK_AUDIO_FORMAT_MP3 });
  CHECK(ek_mp3_info(scratch, odd, &info) == EK_OK && info.rate == 44100 && info.frames == n * 44100u / 37800u);
  odd = ek_pcm_encode(arena, scratch, src, n, 2, 96000, &(ek_audio_encode_t){ .format = EK_AUDIO_FORMAT_MP3, .vbr = true });
  CHECK(ek_mp3_info(scratch, odd, &info) == EK_OK && info.rate == 48000);
  sp_mem_slice_t again = ek_mp3_encode(arena, scratch, src, n, 2, 44100, NULL);
  CHECK(again.len == mp3.len && EK_MEM_EQ(again.data, mp3.data, mp3.len));
  CHECK(!ek_mp3_encode(arena, scratch, src, n, 2, 44101, NULL).len && !ek_mp3_encode(arena, scratch, src, 0, 2, 44100, NULL).len);
  CHECK(!ek_mp3_encode(arena, scratch, src, n, 3, 44100, NULL).len);
  u8 junk[2000];
  for (u32 i = 0; i < sizeof(junk); i++) junk[i] = (u8)ek_hash_rand(11, i);
  CHECK(!ek_mp3_is((sp_mem_slice_t){ .data = junk, .len = sizeof(junk) }));
  CHECK(ek_mp3_info(scratch, (sp_mem_slice_t){ .data = junk, .len = sizeof(junk) }, &info) != EK_OK);
  // Cut anywhere, or with bytes flipped: less sound, never a read past the end (the sanitizers watch).
  for (u32 i = 0; i < 60u; i++) {
    ek_temp_t temp = ek_temp_begin(arena);
    u64 len = i < 30u ? (u64)i * mp3.len / 30u : mp3.len;
    u8 *copy = ek_arena_push(arena, len + 1u, 1);
    EK_MEM_COPY(copy, mp3.data, len);
    for (u32 k = 0; i >= 30u && k < 40u; k++) copy[(u64)ek_hash_rand(i, k) % len] ^= (u8)(1u << (k & 7u));
    sp_mem_slice_t bad = { .data = copy, .len = len };
    if (ek_mp3_info(scratch, bad, &info) == EK_OK && info.frames < 10u * n) {
      void *d = ek_mp3_open(bad, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
      while (d && ek_mp3_read(d, got, 3000) > 0) {}
    }
    ek_temp_end(temp);
  }
  // A file LAME made (tests/data/tone.mp3, 1.5 s: 440 Hz left, 660 Hz right): its length is the source's.
  sp_mem_slice_t lame;
  if (ek_platform_file_read(NULL, arena, sp_str_lit("tests/data/tone.mp3"), &lame) == EK_OK) { // not on the web
    CHECK(ek_mp3_is(lame) && ek_mp3_info(scratch, lame, &info) == EK_OK && info.rate == 44100 && info.frames == 66150);
    s16 *all = ek_arena_push(arena, info.frames * 2 * sizeof(s16), 16);
    void *d = ek_mp3_open(lame, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
    CHECK(d && ek_mp3_read(d, all, (u32)info.frames) == info.frames);
    u32 crossings = 0;
    for (u32 i = 4410; i < 4410 + 22050; i++) crossings += (all[i * 2] < 0) != (all[(i + 1) * 2] < 0);
    CHECK(crossings >= 436 && crossings <= 444);
  }
  ek_arena_destroy(arena);
  ek_arena_destroy(scratch);
}

// The loudest bin of a spectrum outside the ones near multiples of `every`, against the loudest of all, dB.
static f32 dsp_stray(const f32 *bins, u32 count, u32 every) {
  f32 top = 1e-9f, stray = 1e-9f;
  for (u32 i = 4; i < count; i++) {
    u32 m = i % every;
    top = EK_MAX(top, bins[i]);
    if (m > 3u && m < every - 3u) stray = EK_MAX(stray, bins[i]);
  }
  return ek_gain_db(stray / top);
}

static f32 dsp_rms(const f32 *frames, u32 from, u32 to, u32 channel) {
  f64 sum = 0;
  for (u32 i = from; i < to; i++) sum += (f64)frames[i * 2u + channel] * (f64)frames[i * 2u + channel];
  return ek_sqrtf((f32)(sum / (f64)EK_MAX(to - from, 1u)));
}

static void test_dsp(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  const u32 N = 8192;
  f32 *mono = EK_PUSH_ARRAY(arena, f32, N), *scratch = EK_PUSH_ARRAY(arena, f32, N * 2u), *bins = EK_PUSH_ARRAY(arena, f32, N / 2u);
  // Numbers.
  CHECK(ek_absf(ek_note_hz(69) - 440.0f) < 0.01f && ek_absf(ek_note_hz(57) - 220.0f) < 0.01f && ek_absf(ek_note_hz(60) - 261.626f) < 0.02f);
  CHECK(ek_absf(ek_db_gain(-20.0f) - 0.1f) < 1e-5f && ek_absf(ek_gain_db(10.0f) - 20.0f) < 1e-3f && ek_gain_db(0.0f) == -120.0f);
  f32 before = -2.0f;
  for (f32 x = -8.0f; x <= 8.0f; x += 0.01f) {
    f32 y = ek_soft_clip(x);
    CHECK(y >= before - 1e-6f && y >= -1.0f && y <= 1.0f);
    before = y;
  }
  CHECK(ek_absf(ek_soft_clip(0.01f) - 0.01f) < 1e-5f);
  for (f32 x = 0.001f; x < 1000.0f; x *= 1.37f) CHECK(ek_absf(ek_exp2f(ek_log2f(x)) / x - 1.0f) < 3e-5f);
  // The FFT: a sine is in its bin, a constant in the first, and the energy is kept.
  for (u32 i = 0; i < N; i++) mono[i] = 0.5f * ek_sinf(2.0f * EK_PI * (f32)((i * 100u) % N) / (f32)N);
  ek_spectrum(mono, N, scratch, bins);
  CHECK(ek_absf(bins[100] - 0.5f) < 1e-3f && bins[90] < 1e-4f && bins[110] < 1e-4f);
  f32 e0 = 0, e1 = 0;
  for (u32 i = 0; i < 256u; i++) {
    scratch[i * 2u] = ek_hash_rand_f32(1, i) - 0.5f;
    scratch[i * 2u + 1u] = ek_hash_rand_f32(2, i) - 0.5f;
    e0 += scratch[i * 2u] * scratch[i * 2u] + scratch[i * 2u + 1u] * scratch[i * 2u + 1u];
  }
  ek_fft(scratch, 256);
  for (u32 i = 0; i < 512u; i++) e1 += scratch[i] * scratch[i];
  CHECK(ek_absf(e1 / 256.0f / e0 - 1.0f) < 1e-3f);
  // Oscillators at 500 bins of 8192 (2.9 kHz): what isn't a harmonic is alias, the loudest just under 24 kHz. A plain
  // saw's ninth harmonic folds back at -19 dB, a plain triangle's at -38: rounded corners are 9 dB better there.
  const ek_osc_wave_t waves[] = { EK_OSC_SINE, EK_OSC_TRIANGLE, EK_OSC_SAW, EK_OSC_PULSE };
  const f32 most[] = { -80.0f, -47.0f, -28.0f, -28.0f }, level[] = { 0.7071f, 0.577f, 0.577f, 1.0f };
  for (u32 w = 0; w < 4u; w++) {
    ek_osc_t o = {0};
    for (u32 i = 0; i < N; i++) mono[i] = ek_osc_next(&o, waves[w], 500.0f / (f32)N, 0.0f);
    ek_spectrum(mono, N, scratch, bins);
    f32 stray = dsp_stray(bins, N / 2u, 500);
    if (stray > most[w]) EK_LOG(EK_LOG_ERROR, "test", "oscillator {}: alias at {} dB", sp_fmt_uint(w), sp_fmt_float((f64)stray));
    CHECK(stray <= most[w]);
    o = (ek_osc_t){0};
    f32 sum = 0, mean = 0, peak = 0;
    for (u32 i = 0; i < N; i++) {
      f32 x = ek_osc_next(&o, waves[w], 16.0f / (f32)N, 0.0f); // slow: its shape as it is
      sum += x * x;
      mean += x;
      peak = EK_MAX(peak, ek_absf(x));
    }
    CHECK(ek_absf(ek_sqrtf(sum / (f32)N) - level[w]) < 0.02f && ek_absf(mean / (f32)N) < 0.01f && peak < 1.02f);
  }
  // Noise: white is as loud in every octave's bins; pink falls 3 dB from one to the next.
  for (u32 pink = 0; pink < 2u; pink++) {
    ek_noise_t n = {0};
    f32 octave[8] = {0};
    for (u32 round = 0; round < 24u; round++) {
      for (u32 i = 0; i < N; i++) mono[i] = pink ? ek_noise_pink(&n) : ek_noise_white(&n);
      ek_spectrum(mono, N, scratch, bins);
      for (u32 k = 0; k < 8u; k++) for (u32 i = 16u << k; i < 32u << k && i < N / 2u; i++) octave[k] += bins[i] * bins[i] / (f32)(16u << k);
    }
    for (u32 k = 0; k + 1u < 8u; k++) {
      f32 fall = 10.0f * (ek_log2f(octave[k]) - ek_log2f(octave[k + 1u])) * 0.30103f;
      CHECK(ek_absf(fall - (pink ? 3.01f : 0.0f)) < 1.0f);
    }
  }
  // Envelope: the attack arrives in its time, release is a thousandth after its own, a gate again goes on smoothly.
  ek_adsr_t env = {0};
  ek_adsr_set(&env, &(ek_adsr_params_t){ 0.1f, 0.2f, 0.5f, 0.3f }, 48000.0f);
  CHECK(ek_adsr_done(&env) && ek_adsr_next(&env) == 0.0f);
  ek_adsr_gate(&env, true);
  u32 rise = 0;
  while (ek_adsr_next(&env) < 1.0f && rise < 48000u) rise++;
  CHECK(rise > 4700u && rise < 4900u);
  for (u32 i = 0; i < 9600u; i++) ek_adsr_next(&env);
  CHECK(ek_absf(env.level - 0.5f) < 0.002f);
  ek_adsr_gate(&env, false);
  for (u32 i = 0; i < 14400u; i++) ek_adsr_next(&env);
  CHECK(env.level < 0.0006f);
  ek_adsr_gate(&env, true);
  f32 jump = 0, last = env.level;
  for (u32 i = 0; i < 2000u; i++) {
    f32 v = ek_adsr_next(&env);
    jump = EK_MAX(jump, ek_absf(v - last));
    last = v;
  }
  CHECK(jump < 0.001f);
  ek_adsr_gate(&env, false);
  for (u32 i = 0; i < 48000u; i++) ek_adsr_next(&env);
  CHECK(ek_adsr_done(&env));
  // Nothing shrinks forever: a glide arrives, a pluck held ends, a level turned down to 0 is 0.
  f32 glide = 1.0f;
  for (u32 i = 0; i < 200000u; i++) ek_glide_next(&glide, 0.0f, ek_glide(0.01f, 48000.0f));
  CHECK(glide == 0.0f);
  ek_adsr_set(&env, &(ek_adsr_params_t){ 0.01f, 0.1f, 0.0f, 0.1f }, 48000.0f);
  ek_adsr_gate(&env, true);
  for (u32 i = 0; i < 48000u; i++) ek_adsr_next(&env);
  CHECK(ek_adsr_done(&env) && env.level == 0.0f);
  ek_synth_t *quiet = ek_synth_create(arena, 48000);
  f32 *hush = EK_PUSH_ARRAY(arena, f32, 48000u * 2u);
  ek_synth_patch_t none = ek_synth_preset(6);
  none.noise = 0.0f;
  ek_synth_set(quiet, &none);
  ek_synth_note_on(quiet, 60, 1, 0);
  ek_synth_process(quiet, hush, 48000, 48000);
  CHECK(quiet->patch.osc[0].level == 0.0f && quiet->patch.osc[1].level == 0.0f && quiet->patch.noise == 0.0f && quiet->patch.sub == 0.0f);
  ek_adsr_set(&env, &(ek_adsr_params_t){ 0, 0, 1, 0 }, 48000.0f); // no times at all
  ek_adsr_gate(&env, true);
  CHECK(ek_adsr_next(&env) == 1.0f);
  // Filters: what they say they do (ek_biquad_gain) is what they do to a sine; the marks are where they should be.
  for (u32 kind = 0; kind <= (u32)EK_PASS_HIGH_SHELF; kind++) {
    ek_biquad_t f = {0};
    ek_biquad_set(&f, (ek_pass_t)kind, 1000.0f, 0.0f, 9.0f, 48000.0f);
    const f32 hz[] = { 100, 700, 1000, 3000, 15000 };
    for (u32 k = 0; k < EK_ARRAY_COUNT(hz); k++) {
      EK_MEM_ZERO(f.z, sizeof(f.z));
      ek_osc_t o = {0};
      f32 in = 0, out = 0;
      for (u32 i = 0; i < 24000u; i++) {
        f32 x = ek_osc_next(&o, EK_OSC_SINE, hz[k] / 48000.0f, 0.0f), y = ek_biquad_next(&f, 1, x);
        if (i >= 12000u) in += x * x, out += y * y;
      }
      CHECK(ek_absf(ek_sqrtf(out / in) - ek_biquad_gain(&f, hz[k], 48000.0f)) < 0.01f);
    }
    f32 low = ek_gain_db(ek_biquad_gain(&f, 20, 48000)), at = ek_gain_db(ek_biquad_gain(&f, 1000, 48000)), high = ek_gain_db(ek_biquad_gain(&f, 20000, 48000));
    const f32 want[7][3] = { { 0, -3, -99 }, { -99, -3, 0 }, { -99, 0, -99 }, { 0, -99, 0 }, { 0, 9, 0 }, { 9, 4.5f, 0 }, { 0, 4.5f, 9 } };
    const f32 got3[3] = { low, at, high };
    for (u32 k = 0; k < 3u; k++) CHECK(want[kind][k] < -90.0f ? got3[k] < -20.0f : ek_absf(got3[k] - want[kind][k]) < 0.6f);
  }
  ek_svf_t sv = {0};
  ek_svf_set_t set = ek_svf_make(1000.0f, 0.3f, 48000.0f);
  for (u32 kind = 0; kind < 4u; kind++) {
    const f32 hz[] = { 60, 12000 };
    for (u32 k = 0; k < 2u; k++) {
      sv = (ek_svf_t){0};
      ek_osc_t o = {0};
      f32 in = 0, out = 0;
      for (u32 i = 0; i < 24000u; i++) {
        f32 x = ek_osc_next(&o, EK_OSC_SINE, hz[k] / 48000.0f, 0.0f), y = ek_svf_next(&sv, set, (ek_pass_t)kind, x);
        if (i >= 12000u) in += x * x, out += y * y;
      }
      bool passes = kind == (u32)EK_PASS_NOTCH || (kind == (u32)EK_PASS_LOW && k == 0) || (kind == (u32)EK_PASS_HIGH && k == 1);
      CHECK(passes ? ek_absf(out / in - 1.0f) < 0.1f : out / in < 0.02f);
    }
  }
  sv = (ek_svf_t){0};
  f32 worst = 0;
  for (u32 i = 0; i < 200000u; i++) { // cutoff and resonance thrown about on every sample, at full resonance half the time
    set = ek_svf_make(20.0f + 22000.0f * ek_hash_rand_f32(5, i), i & 1u ? 1.0f : ek_hash_rand_f32(6, i), 48000.0f);
    f32 heard = ek_absf(ek_svf_next(&sv, set, EK_PASS_LOW, ek_hash_rand_f32(7, i) * 2.0f - 1.0f));
    worst = EK_MAX(worst, heard);
  }
  CHECK(worst < 200.0f);
  // Effects. An echo: the copy is where and as loud as asked, the next one feedback times that.
  const u32 M = 48000u * 4u;
  f32 *st = EK_PUSH_ARRAY(arena, f32, M * 2u);
  st[0] = st[1] = 1.0f;
  ek_fx_t *fx = ek_fx_create(arena, &(ek_fx_params_t){ .kind = EK_FX_DELAY, .mix = 0.5f, .delay = { .seconds = 0.25f, .feedback = 0.5f, .damp = 0.0001f } }, 1, 48000);
  ek_fx_process(fx, st, M, 48000);
  CHECK(st[0] == 1.0f && ek_absf(st[12000u * 2u] - 0.5f) < 0.01f && ek_absf(st[24000u * 2u + 1u] - 0.25f) < 0.01f && ek_absf(st[11000u * 2u]) < 1e-6f);
  // Ping-pong: left, then right.
  EK_MEM_ZERO(st, M * 2u * sizeof(f32));
  st[0] = st[1] = 1.0f;
  fx = ek_fx_create(arena, &(ek_fx_params_t){ .kind = EK_FX_DELAY, .mix = 1.0f, .delay = { .seconds = 0.25f, .feedback = 0.5f, .damp = 0.0001f, .ping_pong = true } }, 1, 48000);
  ek_fx_process(fx, st, M, 48000);
  CHECK(st[12000u * 2u] > 0.9f && ek_absf(st[12000u * 2u + 1u]) < 0.01f && st[24000u * 2u + 1u] > 0.4f && ek_absf(st[24000u * 2u]) < 0.01f);
  // Reverb: 60 dB down in the time asked for (from the -5 to -35 dB of its decaying energy), nearly alike left and right.
  const f32 times[] = { 0.6f, 2.0f };
  for (u32 k = 0; k < 2u; k++) {
    EK_MEM_ZERO(st, M * 2u * sizeof(f32));
    st[0] = st[1] = 1.0f;
    fx = ek_fx_create(arena, &(ek_fx_params_t){ .kind = EK_FX_REVERB, .mix = 1.0f, .reverb = { .seconds = times[k], .damp = 0.001f } }, 1, 48000);
    ek_fx_process(fx, st, M, 48000);
    f64 total = 0, rest = 0;
    for (u32 i = 1; i < M; i++) total += (f64)st[i * 2u] * (f64)st[i * 2u];
    rest = total;
    u32 t5 = 0, t35 = 0;
    for (u32 i = 1; i < M; i++) {
      rest -= (f64)st[i * 2u] * (f64)st[i * 2u];
      if (!t5 && rest < total * 0.3162) t5 = i;
      if (!t35 && rest < total * 0.0003162) t35 = i;
    }
    f32 rt = (f32)(t35 - t5) * 2.0f / 48000.0f, l = dsp_rms(st, 1, 48000, 0), r = dsp_rms(st, 1, 48000, 1);
    if (ek_absf(rt / times[k] - 1.0f) > 0.2f) EK_LOG(EK_LOG_ERROR, "test", "reverb: {} s asked, {} s", sp_fmt_float((f64)times[k]), sp_fmt_float((f64)rt));
    CHECK(ek_absf(rt / times[k] - 1.0f) <= 0.2f && l > 0.0f && ek_absf(l / r - 1.0f) < 0.3f);
  }
  // Compressor: 12 dB over at 4 to 1 comes out 3 dB over. (Peak detector, so a sine's peak.)
  ek_osc_t tone = {0};
  for (u32 i = 0; i < 48000u; i++) st[i * 2u] = st[i * 2u + 1u] = 0.5012f * ek_osc_next(&tone, EK_OSC_SINE, 997.0f / 48000.0f, 0.0f);
  fx = ek_fx_create(arena, &(ek_fx_params_t){ .kind = EK_FX_COMPRESSOR, .compressor = { .threshold_db = -18.0f, .ratio = 4.0f, .attack = 0.001f, .release = 0.3f } }, 1, 48000);
  ek_fx_process(fx, st, 48000, 48000);
  f32 out_db = ek_gain_db(dsp_rms(st, 24000, 48000, 0) * 1.41421356f);
  CHECK(ek_absf(out_db + 15.0f) < 1.0f);
  // Parameters glide: 24 dB of equaliser switched on doesn't jump; switched off, the sound is what came in, bit for bit.
  tone = (ek_osc_t){0};
  fx = ek_fx_create(arena, (ek_fx_params_t[]){ { .kind = EK_FX_EQ }, { .kind = EK_FX_DRIVE, .off = true }, { .kind = EK_FX_CHORUS, .off = true },
                                               { .kind = EK_FX_REVERB, .off = true }, { .kind = EK_FX_COMPRESSOR, .off = true } }, 5, 48000);
  f32 *dry = EK_PUSH_ARRAY(arena, f32, 96000u * 2u);
  for (u32 i = 0; i < 96000u; i++) dry[i * 2u] = dry[i * 2u + 1u] = 0.05f * ek_osc_next(&tone, EK_OSC_SINE, 300.0f / 48000.0f, 0.0f);
  EK_MEM_COPY(st, dry, 96000u * 2u * sizeof(f32));
  for (u32 b = 0; b < 96000u / 480u; b++) {
    if (b == 50u) ek_fx_set(fx, 0, &(ek_fx_params_t){ .eq = { .low_db = 24.0f, .low_hz = 800.0f } });
    if (b == 100u) ek_fx_set(fx, 0, &(ek_fx_params_t){ .off = true, .eq = { .low_db = 24.0f, .low_hz = 800.0f } });
    ek_fx_process(fx, st + b * 960u, 480, 48000);
  }
  jump = 0;
  for (u32 i = 1; i < 96000u; i++) jump = EK_MAX(jump, ek_absf(st[i * 2u] - st[i * 2u - 2u]));
  CHECK(jump < 0.06f); // a full-sized 300 Hz sine of what comes out moves 0.03 a sample
  CHECK(dsp_rms(st, 40000, 47000, 0) > 10.0f * dsp_rms(dry, 40000, 47000, 0));
  CHECK(EK_MEM_EQ(st + 80000u * 2u, dry + 80000u * 2u, 16000u * 2u * sizeof(f32)));
  // Whatever is thrown at a whole chain, what comes out is a number of a sane size.
  fx = ek_fx_create(arena, (ek_fx_params_t[]){ { .kind = EK_FX_FILTER }, { .kind = EK_FX_EQ }, { .kind = EK_FX_DRIVE }, { .kind = EK_FX_CHORUS },
                                               { .kind = EK_FX_DELAY }, { .kind = EK_FX_REVERB }, { .kind = EK_FX_COMPRESSOR } }, 7, 44100);
  f32 sane = 0;
  for (u32 round = 0; round < 300u; round++) {
    u32 i = round % 7u;
    ek_fx_params_t p = {0};
    f32 *v = (f32 *)&p.filter;
    for (u32 k = 0; k < 4u; k++) {
      f32 x = ek_hash_rand_f32(round, k), big = ek_hash_rand_f32(round, k + 9u) < 0.3f ? 1000.0f : 2.0f;
      if ((i != 0 || k) && (i != 4u || k < 3u)) v[k] = (x * 2.0f - 1.0f) * big;
    }
    if (i == 1u || i == 2u || i == 6u) for (u32 k = 0; k < 4u; k++) v[k] = EK_CLAMP(v[k], -24.0f, 24.0f); // gains in dB
    if (i == 0u) p.filter.kind = (ek_pass_t)(round % 4u);
    if (i == 4u) p.delay.ping_pong = round & 1u;
    ek_fx_set(fx, i, &p);
    for (u32 k = 0; k < 512u; k++) st[k] = ek_hash_rand_f32(8, round * 512u + k) * 2.0f - 1.0f;
    ek_fx_process(fx, st, 256, 44100);
    for (u32 k = 0; k < 512u; k++) sane = ek_absf(st[k]) < 1e6f ? EK_MAX(sane, ek_absf(st[k])) : 1e9f;
  }
  CHECK(sane < 1e6f);
  // The synthesizer: notes start on their frame, whatever sizes the blocks come in, and end.
  ek_synth_t *a = ek_synth_create(arena, 48000), *b = ek_synth_create(arena, 48000);
  ek_synth_patch_t patch = ek_synth_preset(3);
  ek_synth_t *both[2] = { a, b };
  f32 *one = EK_PUSH_ARRAY(arena, f32, 96000u * 2u), *two = EK_PUSH_ARRAY(arena, f32, 96000u * 2u);
  for (u32 k = 0; k < 2u; k++) {
    ek_synth_set(both[k], &patch);
    ek_synth_start_at(both[k], 1000);
    CHECK(ek_synth_note_on(both[k], 69, 0.8f, 1000 + 4801) && ek_synth_note_off(both[k], 69, 1000 + 20000));
    for (u32 i = 0; i < 40u; i++) ek_synth_note_on(both[k], 40.0f + (f32)i, 0.5f, 1000 + 24000 + i * 37u);
    for (u32 i = 0; i < 40u; i++) ek_synth_note_off(both[k], 40.0f + (f32)i, 1000 + 48000 + i * 3u);
  }
  ek_synth_process(a, one, 96000, 48000);
  for (u32 at = 0, k = 0; at < 96000u; k++) {
    u32 n = EK_MIN(1u + ek_hash_rand(4, k) % 700u, 96000u - at);
    ek_synth_process(b, two + at * 2u, n, 48000);
    at += n;
  }
  CHECK(EK_MEM_EQ(one, two, 96000u * 2u * sizeof(f32)));
  u32 first = 0;
  while (first < 96000u && one[first * 2u] == 0.0f) first++;
  CHECK(first >= 4801u && first <= 4803u);
  CHECK(dsp_rms(one, 5000, 12000, 0) > 0.005f && dsp_rms(one, 94000, 96000, 0) < 0.001f);
  EK_MEM_ZERO(one, 96000u * 2u * sizeof(f32));
  ek_synth_note_on(a, 60, 1, 0);
  ek_synth_process(a, one, 1000, 48000);
  CHECK(ek_synth_playing(a) >= 1u);
  ek_synth_all_off(a, 0);
  for (u32 i = 0; i < 4u; i++) ek_synth_process(a, one, 48000, 48000);
  CHECK(ek_synth_playing(a) == 0u);
  for (u32 p = 0; p < EK_SYNTH_PRESETS; p++) { // every preset sounds its note (the wind's is a band of noise), and isn't too loud
    ek_synth_t *s = ek_synth_create(arena, 48000);
    patch = ek_synth_preset(p);
    patch.lfo_pitch = 0.0f;
    ek_synth_set(s, &patch);
    ek_synth_process(s, one, 4800, 48000); // the patch settles
    EK_MEM_ZERO(one, 96000u * 2u * sizeof(f32));
    for (u32 i = 0; i < 3u; i++) ek_synth_note_on(s, 69.0f + (p == 1u || p == 4u ? 0.0f : (f32)(i * 12u)), 1.0f, 0);
    ek_synth_process(s, one, 60000, 48000);
    f32 peak = 0;
    for (u32 i = 0; i < 120000u; i++) peak = EK_MAX(peak, ek_absf(one[i]));
    CHECK(peak > 0.02f && peak < 1.6f);
    for (u32 i = 0; i < N; i++) mono[i] = one[(i + 4800u) * 2u] + one[(i + 4800u) * 2u + 1u];
    ek_spectrum(mono, N, scratch, bins);
    f32 near_note = 0, all = 1e-9f;
    for (u32 i = 4; i < N / 2u; i++) {
      f32 hz = (f32)i * 48000.0f / (f32)N, k = hz / 220.0f, d = ek_absf(k - ek_floorf(k + 0.5f));
      all += bins[i] * bins[i];
      if (d < 0.06f) near_note += bins[i] * bins[i];
    }
    CHECK(p == 6u || p == 5u || near_note > 0.8f * all); // the bell's second oscillator isn't a harmonic
    CHECK(ek_synth_preset_name(p)[0]);
  }
  for (u32 i = 0; i < 1024u; i++) CHECK(ek_synth_note_on(a, 60, 1, UINT64_MAX));
  CHECK(!ek_synth_note_on(a, 60, 1, UINT64_MAX)); // full: refused, nothing lost
  // The same sound on every platform.
  ek_synth_t *s = ek_synth_create(arena, 48000);
  patch = ek_synth_preset(2);
  ek_synth_set(s, &patch);
  fx = ek_fx_create(arena, (ek_fx_params_t[]){ { .kind = EK_FX_CHORUS }, { .kind = EK_FX_DELAY }, { .kind = EK_FX_REVERB }, { .kind = EK_FX_COMPRESSOR } }, 4, 48000);
  EK_MEM_ZERO(one, 96000u * 2u * sizeof(f32));
  for (u32 i = 0; i < 4u; i++) ek_synth_note_on(s, 48.0f + (f32)i * 5.0f, 0.7f, i * 6000u);
  ek_synth_process(s, one, 48000, 48000);
  ek_fx_process(fx, one, 48000, 48000);
  u32 crc = ek_crc32(0, one, 48000u * 2u * sizeof(f32));
  CHECK(crc == 3912353884u);
  // A note for now doesn't wait behind one for later.
  s = ek_synth_create(arena, 48000);
  ek_synth_note_on(s, 60, 1, 40000);
  ek_synth_process(s, one, 4800, 48000);
  ek_synth_note_on(s, 64, 1, 0);
  ek_synth_process(s, one, 64, 48000);
  CHECK(ek_synth_playing(s) == 1u);
  ek_synth_note_on(s, 67, 1, 20000);
  ek_synth_process(s, one, 20000, 48000);
  CHECK(ek_synth_playing(s) == 2u);
  ek_synth_process(s, one, 20000, 48000);
  CHECK(ek_synth_playing(s) == 3u);
  ek_arena_destroy(arena);
}

static void test_mixer(u32 *failures, ek_arena_t *arena) {
  enum { RATE = 48000 };
  f32 out[4096 * 2];

  // Constant mono at the mixer's rate: unity in the centre, constant power when panned.
  s16 half[4000];
  for (u32 i = 0; i < 4000; i++) half[i] = 16384; // 0.5
  ek_audio_sound_t mono = { .info = { .channels = 1, .rate = RATE, .frames = 4000 }, .pcm = half };
  ek_mixer_t *m = ek_mixer_create(arena, RATE);
  audio_send(m, audio_play(0, &mono, (ek_mix_play_t){0}));
  ek_mixer_render(m, out, 1000);
  CHECK(out[0] == 0.5f && out[1] == 0.5f && out[1998] == 0.5f && out[1999] == 0.5f);
  CHECK(ek_mixer_clock(m) == 1000);
  CHECK(audio_near(ek_mixer_peak(m, 0), 0.5f, 1e-6f));
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_PAN, .slot = 0, .handle = 100, .value = -1.0f });
  ek_mixer_render(m, out, 1000);
  CHECK(audio_near(out[1998], 0.70710678f, 1e-4f) && audio_near(out[1999], 0.0f, 1e-4f));
  f32 l, r;
  ek_mixer_pan_mono(0.3f, &l, &r);
  CHECK(audio_near(l * l + r * r, 2.0f, 1e-4f));
  // The pan moved over the declick time, not at once.
  CHECK(out[2] > 0.5f && out[2] < 0.70710678f);

  // Stop: a 5 ms fade, then the slot reports the handle.
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_STOP, .slot = 0, .handle = 100 });
  ek_mixer_render(m, out, 1000);
  CHECK(out[0] > 0.0f && out[2 * 239] < 0.01f && out[2 * 300] == 0.0f);
  CHECK(ek_mixer_voice_ended(m, 0) == 100);
  ek_mixer_render(m, out, 100);
  CHECK(out[0] == 0.0f);

  // A sound that ends by itself, and a command for a voice that is gone.
  audio_send(m, audio_play(1, &mono, (ek_mix_play_t){0}));
  ek_mixer_render(m, out, 4096);
  ek_mixer_render(m, out, 100);
  CHECK(ek_mixer_voice_ended(m, 1) == 101);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_GAIN, .slot = 1, .handle = 101, .value = 3.0f });
  ek_mixer_render(m, out, 100);
  CHECK(out[0] == 0.0f);

  // Scheduled start: frame-exact inside a period.
  m = ek_mixer_create(arena, RATE);
  ek_mixer_render(m, out, 1000);
  audio_send(m, audio_play(2, &mono, (ek_mix_play_t){ .at = 1500 }));
  ek_mixer_render(m, out, 1000);
  CHECK(out[2 * 499] == 0.0f && out[2 * 500] == 0.5f);

  // Pitch: Catmull-Rom reproduces a straight line, so half pitch is exact.
  s16 line[3000];
  for (u32 i = 0; i < 3000; i++) line[i] = (s16)(i * 8);
  ek_audio_sound_t ramp = { .info = { .channels = 1, .rate = RATE, .frames = 3000 }, .pcm = line };
  m = ek_mixer_create(arena, RATE);
  audio_send(m, audio_play(0, &ramp, (ek_mix_play_t){ .pitch = 0.5f, .start = 100 }));
  ek_mixer_render(m, out, 2000);
  bool exact = true;
  for (u32 k = 10; k < 2000; k++) exact &= audio_near(out[k * 2], (100.0f + 0.5f * (f32)k) * 8.0f / 32768.0f, 2e-6f);
  CHECK(exact);
  // The rate ratio is the same thing: a 24 kHz sound lasts twice as long at 48 kHz.
  ek_audio_sound_t slow = { .info = { .channels = 1, .rate = RATE / 2, .frames = 1000 }, .pcm = half };
  audio_send(m, audio_play(3, &slow, (ek_mix_play_t){0}));
  ek_mixer_render(m, out, 1990);
  CHECK(ek_mixer_voice_ended(m, 3) != 103);
  ek_mixer_render(m, out, 20);
  CHECK(ek_mixer_voice_ended(m, 3) == 103);

  // Loops: a 100-frame stereo pattern repeats exactly, past many window refills.
  s16 pat[200];
  for (u32 i = 0; i < 100; i++) {
    pat[i * 2] = (s16)(i * 100);
    pat[i * 2 + 1] = (s16)(-(s32)i * 50);
  }
  ek_audio_sound_t loop = { .info = { .channels = 2, .rate = RATE, .frames = 100 }, .pcm = pat };
  m = ek_mixer_create(arena, RATE);
  audio_send(m, audio_play(5, &loop, (ek_mix_play_t){ .loop = true }));
  bool periodic = true;
  for (u32 pass = 0; pass < 5; pass++) {
    ek_mixer_render(m, out, 3000);
    for (u32 k = 0; k < 3000; k++) {
      u32 i = (pass * 3000 + k) % 100;
      periodic &= out[k * 2] == (f32)pat[i * 2] / 32768.0f && out[k * 2 + 1] == (f32)pat[i * 2 + 1] / 32768.0f;
    }
  }
  CHECK(periodic);
  // A loop region inside the sound.
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_STOP, .slot = 5, .handle = 105, .ramp = 1 });
  audio_send(m, audio_play(6, &loop, (ek_mix_play_t){ .loop = true, .loop_start = 40, .loop_end = 60 }));
  ek_mixer_render(m, out, 200);
  CHECK(out[2 * 59] == (f32)pat[59 * 2] / 32768.0f && out[2 * 60] == (f32)pat[40 * 2] / 32768.0f &&
        out[2 * 80] == (f32)pat[40 * 2] / 32768.0f);

  // Buses: a child at half gain, a grandchild muted, a removed bus falling back to the master.
  m = ek_mixer_create(arena, RATE);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS, .slot = 1, .handle = 0 });
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS, .slot = 2, .handle = 1 });
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS_GAIN, .slot = 1, .value = 0.5f, .ramp = 1 });
  audio_send(m, audio_play(0, &mono, (ek_mix_play_t){ .bus = 2, .loop = true }));
  ek_mixer_render(m, out, 500);
  CHECK(out[2 * 400] == 0.25f);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS_MUTE, .slot = 2, .value = 1.0f });
  ek_mixer_render(m, out, 500);
  CHECK(out[2 * 400] == 0.0f);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS_REMOVE, .slot = 2 });
  ek_mixer_render(m, out, 10);
  CHECK(out[0] == 0.5f); // on the master now, at full gain

  // A low-pass bus turns a square wave's edges into curves.
  s16 sq[400];
  for (u32 i = 0; i < 400; i++) sq[i] = (i / 50) % 2 ? 16384 : -16384;
  ek_audio_sound_t square = { .info = { .channels = 1, .rate = RATE, .frames = 400 }, .pcm = sq };
  m = ek_mixer_create(arena, RATE);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS, .slot = 1 });
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_BUS_LOWPASS, .slot = 1, .value = 500.0f });
  audio_send(m, audio_play(0, &square, (ek_mix_play_t){ .bus = 1 }));
  ek_mixer_render(m, out, 400);
  CHECK(out[2 * 51] > -0.5f && out[2 * 51] < 0.5f && out[2 * 99] > 0.3f);

  // A callback voice, an effect on the master, and a pushed stream that runs dry.
  f32 quarter = 0.25f;
  m = ek_mixer_create(arena, RATE);
  ek_mix_cmd_t gen = { .op = EK_MIX_PLAY, .source = EK_MIX_SOURCE_FN, .slot = 7, .handle = 107,
                       .play = { .fn = audio_const_fn, .user = &quarter, .params = { .gain = 1.0f, .pitch = 1.0f } } };
  audio_send(m, gen);
  ek_mixer_render(m, out, 100);
  CHECK(out[50] == 0.25f);
  f32 *ring = ek_arena_push(arena, 1024 * sizeof(f32), 16);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_STOP, .slot = 7, .handle = 107, .ramp = 1 });
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_STREAM, .slot = 3,
                                .stream = { .data = ring, .capacity = 1024, .channels = 1, .rate = RATE } });
  ek_mix_stream_t *st = ek_mixer_stream(m, 3);
  for (u32 i = 0; i < 600; i++) ring[i] = 0.1f;
  sp_atomic_u32_store(&st->write, 600, SP_ATOMIC_RELEASE);
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_PLAY, .source = EK_MIX_SOURCE_STREAM, .slot = 8, .handle = 108,
                                .play = { .stream = 3, .params = { .gain = 1.0f, .pitch = 1.0f } } });
  ek_mixer_render(m, out, 1000);
  CHECK(out[2 * 10] == 0.1f && out[2 * 590] == 0.1f && out[2 * 700] == 0.0f);
  CHECK(sp_atomic_u32_load(&st->read, SP_ATOMIC_RELAXED) == 600);
  CHECK(ek_mixer_voice_ended(m, 8) != 108); // waiting for more
  audio_send(m, (ek_mix_cmd_t){ .op = EK_MIX_RELEASE, .source = EK_MIX_SOURCE_STREAM, .release = ring });
  ek_mixer_render(m, out, 10);
  CHECK(ek_mixer_voice_ended(m, 8) == 108);

  // Streamed QOA through a decoder matches the decoded PCM.
  u64 n = EK_QOA_FRAME * 2 + 300;
  s16 *src = ek_arena_push(arena, n * sizeof(s16), 16);
  for (u64 i = 0; i < n; i++) src[i] = (s16)(10000.0f * ek_sinf((f32)i * 0.05f));
  sp_mem_slice_t qoa = ek_qoa_encode(arena, src, n, 1, RATE);
  ek_audio_info_t info;
  ek_qoa_info(qoa, &info);
  s16 *dec_pcm = ek_arena_push(arena, (u64)3 * EK_QOA_FRAME * sizeof(s16), 16);
  ek_qoa_decode_frames(qoa, &info, 0, 3, dec_pcm);
  ek_audio_sound_t streamed = { .codec = EK_AUDIO_QOA, .info = info, .file = qoa };
  ek_audio_decoder_t dec = { .qoa_samples = ek_arena_push(arena, EK_QOA_FRAME * 2 * sizeof(s16), 16) };
  CHECK(ek_audio_decoder_start(&dec, &streamed));
  m = ek_mixer_create(arena, RATE);
  ek_mix_cmd_t sp = audio_play(9, &streamed, (ek_mix_play_t){0});
  sp.play.decoder = &dec;
  audio_send(m, sp);
  bool same = true;
  for (u64 done = 0; done < n; done += 4096) {
    u32 count = (u32)EK_MIN((u64)4096, n - done);
    ek_mixer_render(m, out, count);
    for (u32 k = 0; k < count; k++) same &= out[k * 2] == (f32)dec_pcm[done + k] / 32768.0f;
  }
  CHECK(same);
  ek_mixer_render(m, out, 10);
  CHECK(ek_mixer_voice_ended(m, 9) == 109);

  // Commands wait for publish, and a full ring refuses more.
  m = ek_mixer_create(arena, RATE);
  ek_mix_cmd_t p0 = audio_play(0, &mono, (ek_mix_play_t){0});
  ek_mixer_push(m, &p0);
  ek_mixer_render(m, out, 10);
  CHECK(out[0] == 0.0f && ek_mixer_applied(m) == 0);
  ek_mixer_publish(m);
  ek_mixer_render(m, out, 10);
  CHECK(out[0] == 0.5f && ek_mixer_applied(m) == 1);
  ek_mix_cmd_t nop = { .op = EK_MIX_NOP };
  u32 pushed = 0;
  while (ek_mixer_push(m, &nop) && pushed < EK_MIXER_COMMANDS + 10) pushed++;
  CHECK(pushed == EK_MIXER_COMMANDS);
}

// A test signal for QOA: kind 0 music-like (sines, a chirp, noise), 1 full-scale
// square waves (clipping, big residuals), 2 full-scale noise, 3 silence.
static void qoa_signal(u32 kind, u64 n, u32 channels, s16 *out, u64 seed) {
  ek_rng_t rng = ek_rng_seed(seed, 7);
  for (u64 i = 0; i < n; i++) {
    for (u32 c = 0; c < channels; c++) {
      f32 t = (f32)i / 48000.0f;
      f32 v = 0.0f;
      if (kind == 0) {
        v = 9000.0f * ek_sinf(t * (220.0f + 110.0f * (f32)c) * 6.2831853f) + 6000.0f * ek_sinf(t * t * 2000.0f * 6.2831853f) +
            1500.0f * (ek_rng_f32(&rng) * 2.0f - 1.0f);
      } else if (kind == 1) {
        v = ((i / (37u + c * 11u)) & 1u) ? 32767.0f : -32768.0f;
      } else if (kind == 2) {
        v = (f32)ek_rng_range(&rng, -32768, 32767);
      }
      out[i * channels + c] = (s16)EK_CLAMP(v, -32768.0f, 32767.0f);
    }
  }
}

static void test_qoa(u32 *failures, ek_arena_t *arena) {
  ek_temp_t temp = ek_temp_begin(arena);
  // Every channel count, lengths around slice and frame edges, four kinds of signal.
  static const u64 lengths[] = { 1, 19, 20, 21, EK_QOA_FRAME - 1, EK_QOA_FRAME, EK_QOA_FRAME + 1, EK_QOA_FRAME * 2 + 777 };
  u32 crc = 0;
  for (u32 kind = 0; kind < 4; kind++) {
    for (u32 ch = 1; ch <= EK_QOA_MAX_CHANNELS; ch++) {
      for (u32 li = 0; li < EK_ARRAY_COUNT(lengths); li++) {
        u64 n = lengths[li];
        ek_temp_t each = ek_temp_begin(arena);
        s16 *src = ek_arena_push(arena, n * ch * sizeof(s16), 16);
        qoa_signal(kind, n, ch, src, kind * 100u + ch * 10u + li);
        sp_mem_slice_t file = ek_qoa_encode(arena, src, n, ch, 48000);
        CHECK(file.len == EK_QOA_HEADER_SIZE + ((n + EK_QOA_FRAME - 1) / EK_QOA_FRAME) * (8u + 16u * ch) +
                              ((n + EK_QOA_SLICE_LEN - 1) / EK_QOA_SLICE_LEN) * 8u * ch);
        crc = ek_crc32(crc, file.data, file.len);
        ek_qoa_desc_t desc;
        s16 *dec = NULL;
        CHECK(ek_qoa_decode(arena, file, &desc, &dec) == EK_OK);
        CHECK(desc.channels == ch && desc.rate == 48000 && desc.samples == n);
        if (dec) crc = ek_crc32(crc, dec, n * ch * sizeof(s16));
        if (kind == 0 && dec) { // lossy, but close: better than 25 dB
          f64 err = 0, sig = 0;
          for (u64 i = 0; i < n * ch; i++) {
            f64 d = (f64)dec[i] - (f64)src[i];
            err += d * d;
            sig += (f64)src[i] * (f64)src[i];
          }
          CHECK(n < 100 || sig > 300.0 * err);
        }

        ek_temp_end(each);
      }
    }
  }
  // The bytes and samples the reference (qoa.h) gave for all of the above, and
  // ours matched before it was removed (2026-12-02), damaged frames included.
  CHECK(crc == 3876028940u);

  // Frames one at a time, as a stream (a file header of 0 samples) whose
  // second half changes channels and rate: frame by frame it decodes, whole it
  // doesn't (one buffer can't change channels), and as a sound it isn't one.
  s16 src[EK_QOA_FRAME * 2 * 2];
  qoa_signal(0, EK_QOA_FRAME * 2, 2, src, 5);
  u8 *stream = ek_arena_push(arena, 4 * ek_qoa_max_frame_size(2) + 8, 16);
  ek_qoa_desc_t enc = { .channels = 2, .rate = 44100, .samples = 0 };
  ek_qoa_encode_start(&enc);
  u64 p = ek_qoa_encode_header(&enc, stream, 8);
  p += ek_qoa_encode_frame(&enc, src, EK_QOA_FRAME, stream + p, ek_qoa_max_frame_size(2));
  p += ek_qoa_encode_frame(&enc, src + EK_QOA_FRAME * 2, 300, stream + p, ek_qoa_max_frame_size(2));
  ek_audio_info_t info;
  CHECK(ek_qoa_info((sp_mem_slice_t){ stream, p }, &info) == EK_OK && info.frames == EK_QOA_FRAME + 300 && info.channels == 2);
  ek_qoa_desc_t desc;
  s16 *dec = NULL;
  CHECK(ek_qoa_decode(arena, (sp_mem_slice_t){ stream, p }, &desc, &dec) == EK_OK && desc.samples == EK_QOA_FRAME + 300);
  u64 two = p;
  enc.channels = 1, enc.rate = 22050;
  p += ek_qoa_encode_frame(&enc, src, 100, stream + p, ek_qoa_max_frame_size(1));
  CHECK(ek_qoa_decode(arena, (sp_mem_slice_t){ stream, p }, &desc, &dec) == EK_ERR_UNSUPPORTED);
  CHECK(ek_qoa_info((sp_mem_slice_t){ stream, p }, &info) != EK_OK);
  ek_qoa_desc_t sd = { 0 };
  CHECK(ek_qoa_decode_header((sp_mem_slice_t){ stream, p }, &sd) == EK_OK && sd.samples == 0);
  ek_qoa_frame_t f;
  s16 *out = ek_arena_push(arena, (u64)EK_QOA_FRAME * 2 * sizeof(s16), 16);
  CHECK(ek_qoa_decode_frame(&sd, (sp_mem_slice_t){ stream + 8, p - 8 }, out, (u64)EK_QOA_FRAME * 2, &f) == EK_OK);
  CHECK(ek_qoa_decode_frame(&sd, (sp_mem_slice_t){ stream + two, p - two }, out, (u64)EK_QOA_FRAME * 2, &f) == EK_OK);
  CHECK(f.channels == 1 && f.rate == 22050 && f.samples == 100 && sd.channels == 1 && sd.rate == 22050);

  // Bad input: every error is a value, never a read out of bounds.
  sp_mem_slice_t file = ek_qoa_encode(arena, src, EK_QOA_FRAME + 300, 2, 44100);
  CHECK(ek_qoa_decode_header((sp_mem_slice_t){ file.data, 15 }, &desc) == EK_ERR_INVALID_DATA);
  CHECK(ek_qoa_decode(arena, (sp_mem_slice_t){ file.data, file.len - 1 }, &desc, &dec) == EK_ERR_INVALID_DATA);
  CHECK(dec && desc.samples == EK_QOA_FRAME); // the frames before the cut
  CHECK(ek_qoa_decode_frame(&desc, (sp_mem_slice_t){ file.data + 8, file.len - 8 }, out, 100, &f) == EK_ERR_INVALID_ARGUMENT);
  CHECK(ek_qoa_encode_frame(&enc, src, EK_QOA_FRAME + 1, stream, 1u << 20) == 0);
  CHECK(ek_qoa_encode_frame(&enc, src, 10, stream, 10) == 0);
  CHECK(ek_qoa_encode(arena, src, 10, 9, 44100).len == 0 && ek_qoa_encode(arena, src, 10, 2, 0).len == 0);
  u8 *bad = ek_arena_push(arena, file.len, 16);
  EK_MEM_COPY(bad, file.data, file.len);
  bad[8] = 9; // 9 channels: allowed by the format, beyond what we decode
  CHECK(ek_qoa_decode_header((sp_mem_slice_t){ bad, file.len }, &desc) == EK_ERR_UNSUPPORTED);
  bad[8] = 2;
  bad[15] ^= 1; // the frame size
  CHECK(ek_qoa_read_frame_header((sp_mem_slice_t){ bad + 8, file.len - 8 }, &f) == EK_ERR_INVALID_DATA);
  bad[15] ^= 1;
  bad[0] = 'x';
  CHECK(ek_qoa_decode_header((sp_mem_slice_t){ bad, file.len }, &desc) == EK_ERR_INVALID_DATA);
  ek_rng_t rng = ek_rng_seed(11, 1);
  for (u32 round = 0; round < 2000; round++) { // random damage and cuts
    ek_temp_t each = ek_temp_begin(arena);
    EK_MEM_COPY(bad, file.data, file.len);
    for (u32 k = 0; k < 1 + round % 6; k++) bad[ek_rng_below(&rng, (u32)file.len)] = (u8)ek_rng_u32(&rng);
    u64 len = round % 3 ? file.len : ek_rng_below(&rng, (u32)file.len + 1);
    ek_qoa_decode(arena, (sp_mem_slice_t){ bad, len }, &desc, &dec);
    ek_qoa_info((sp_mem_slice_t){ bad, len }, &info);
    ek_temp_end(each);
  }
  ek_temp_end(temp);
}

static void test_audio(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  test_qoa(failures, arena);
  test_audio_codecs(failures, arena);
  test_mp3(failures);
  test_dsp(failures);
  test_mixer(failures, arena);
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// Vector shapes: polygons through Slug records (checked with the CPU
// reference of the shader's coverage), and the spline maths.

static f32 polygon_cover(const ek_vec2_t *pts, u32 n, ek_vec2_t at, u32 *words, u32 cap) {
  ek_curve_t curves[16];
  f32 x0 = pts[0].x, y0 = pts[0].y, x1 = x0, y1 = y0;
  for (u32 i = 0; i < n; i++) {
    ek_vec2_t a = pts[i], b = pts[(i + 1u) % n];
    curves[i] = (ek_curve_t){ a, { 0.5f * (a.x + b.x), 0.5f * (a.y + b.y) }, b, true };
    x0 = EK_MIN(x0, a.x);
    y0 = EK_MIN(y0, a.y);
    x1 = EK_MAX(x1, a.x);
    y1 = EK_MAX(y1, a.y);
  }
  ek_glyph_outline_t o = { .curves = curves, .curve_count = n, .bounds = { x0, y0, x1 - x0, y1 - y0 } };
  u32 len = ek_slug_build(&o, words, cap);
  if (!len || len == UINT32_MAX) return -1.0f;
  return ek_slug_coverage(words, 0, at.x, at.y, 64.0f, 64.0f, false); // 64 pixels per unit: coverage is in or out
}

static void test_vector(u32 *failures) {
  u32 words[2048];
  // A star (concave), y down as draw coordinates are.
  ek_vec2_t star[10];
  for (u32 i = 0; i < 10; i++) {
    f32 a = (f32)i * 0.6283185f - 1.5707963f, r = i % 2 ? 0.4f : 1.0f;
    star[i] = (ek_vec2_t){ r * ek_cosf(a), r * ek_sinf(a) };
  }
  CHECK(polygon_cover(star, 10, (ek_vec2_t){ 0.0f, 0.0f }, words, 2048) > 0.99f);   // the middle
  CHECK(polygon_cover(star, 10, (ek_vec2_t){ 0.0f, -0.9f }, words, 2048) > 0.99f);  // the top point
  CHECK(polygon_cover(star, 10, (ek_vec2_t){ 0.0f, 0.7f }, words, 2048) < 0.01f);   // between the bottom points
  CHECK(polygon_cover(star, 10, (ek_vec2_t){ 1.2f, 0.0f }, words, 2048) < 0.01f);   // outside
  // Wound the other way round: the same fill.
  ek_vec2_t back[10];
  for (u32 i = 0; i < 10; i++) back[i] = star[9 - i];
  CHECK(polygon_cover(back, 10, (ek_vec2_t){ 0.0f, 0.0f }, words, 2048) > 0.99f);
  // A pentagram in one stroke crosses itself: nonzero fills the middle pentagon too.
  ek_vec2_t gram[5];
  for (u32 i = 0; i < 5; i++) {
    f32 a = (f32)(i * 2u) * 1.2566371f - 1.5707963f;
    gram[i] = (ek_vec2_t){ ek_cosf(a), ek_sinf(a) };
  }
  CHECK(polygon_cover(gram, 5, (ek_vec2_t){ 0.0f, 0.0f }, words, 2048) > 0.99f);
  CHECK(polygon_cover(gram, 5, (ek_vec2_t){ 0.0f, -0.8f }, words, 2048) > 0.99f);
  CHECK(polygon_cover(gram, 5, (ek_vec2_t){ 0.0f, 0.9f }, words, 2048) < 0.01f);
  // A pixel centred on an edge is half covered.
  ek_vec2_t square[4] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
  f32 edge = polygon_cover(square, 4, (ek_vec2_t){ 1.0f, 0.5f }, words, 2048);
  CHECK(edge > 0.4f && edge < 0.6f);
  CHECK(polygon_cover(square, 4, (ek_vec2_t){ 0.5f, 0.5f }, words, 2048) > 0.99f);
  CHECK(ek_slug_build(&(ek_glyph_outline_t){ .curves = NULL, .curve_count = 0 }, words, 2048) == 0);

  // Splines: Catmull-Rom passes through its inner points, Bezier through its ends,
  // B-spline segments meet (C2: at least in position).
  ek_vec2_t p[5] = { { 0, 0 }, { 10, 5 }, { 20, -5 }, { 30, 10 }, { 40, 0 } };
  ek_vec2_t a = ek_catmull_rom(p[0], p[1], p[2], p[3], 0.0f), b = ek_catmull_rom(p[0], p[1], p[2], p[3], 1.0f);
  CHECK(ek_absf(a.x - 10) < 1e-4f && ek_absf(a.y - 5) < 1e-4f && ek_absf(b.x - 20) < 1e-4f && ek_absf(b.y + 5) < 1e-4f);
  ek_vec2_t c = ek_bezier_cubic(p[0], p[1], p[2], p[3], 1.0f), q = ek_bezier_quadratic(p[0], p[1], p[2], 0.5f);
  CHECK(ek_absf(c.x - 30) < 1e-4f && ek_absf(c.y - 10) < 1e-4f);
  CHECK(ek_absf(q.x - 10) < 1e-4f && ek_absf(q.y - 1.25f) < 1e-4f);
  ek_vec2_t s0 = ek_spline_point(EK_SPLINE_BASIS, p, 0, 1.0f), s1 = ek_spline_point(EK_SPLINE_BASIS, p, 1, 0.0f);
  CHECK(ek_absf(s0.x - s1.x) < 1e-4f && ek_absf(s0.y - s1.y) < 1e-4f);
  CHECK(ek_spline_segments(EK_SPLINE_LINEAR, 5) == 4 && ek_spline_segments(EK_SPLINE_CATMULL_ROM, 5) == 2 &&
        ek_spline_segments(EK_SPLINE_BEZIER_QUADRATIC, 5) == 2 && ek_spline_segments(EK_SPLINE_BEZIER_CUBIC, 7) == 2 &&
        ek_spline_segments(EK_SPLINE_BEZIER_CUBIC, 3) == 0);
}

// Coverage of a shape's fill at p (64 pixels per unit: in or out), either rule.
static f32 shape_cover(const ek_shape_t *sh, ek_vec2_t p, bool even_odd, ek_arena_t *arena) {
  u32 cap = sh->curve_count + ek_shape_contours(sh);
  ek_curve_t *curves = EK_PUSH_ARRAY(arena, ek_curve_t, cap);
  u32 n = ek_shape_fill_curves(sh, curves, cap);
  u32 wcap = 64u + n * 40u;
  u32 *words = EK_PUSH_ARRAY(arena, u32, wcap);
  ek_glyph_outline_t o = { .curves = curves, .curve_count = n, .bounds = sh->bounds };
  u32 len = ek_slug_build(&o, words, wcap);
  if (!len || len == UINT32_MAX) return -1.0f;
  return ek_slug_coverage(words, 0, p.x, p.y, 64.0f, 64.0f, even_odd);
}

static void test_shapes_svg(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0)); // scratch arenas
  // Building: contours, closing, bounds, arcs within tolerance.
  ek_shape_t s = ek_shape_make(arena, 256);
  ek_shape_circle(&s, (ek_vec2_t){ 50, 58 }, 22);
  CHECK(ek_shape_contours(&s) == 1 && s.curve_count >= 8);
  u32 first, count;
  bool closed;
  ek_shape_contour(&s, 0, &first, &count, &closed);
  CHECK(closed && first == 0 && count == s.curve_count);
  CHECK(s.curves[count - 1u].p2.x == s.curves[0].p0.x && s.curves[count - 1u].p2.y == s.curves[0].p0.y); // closed exactly
  f32 worst = 0.0f;
  for (u32 i = 0; i < s.curve_count; i++) {
    for (u32 k = 0; k <= 8; k++) {
      ek_vec2_t q = ek_bezier_quadratic(s.curves[i].p0, s.curves[i].p1, s.curves[i].p2, (f32)k / 8.0f);
      f32 r = ek_sqrtf((q.x - 50) * (q.x - 50) + (q.y - 58) * (q.y - 58));
      worst = EK_MAX(worst, ek_absf(r - 22.0f));
    }
  }
  CHECK(worst <= EK_SHAPE_TOLERANCE * 1.5f);
  // The Slug double root: a ray between a curve's control point and its
  // apex crosses nothing (it once left ticks above circles).
  for (s32 dx = -10; dx <= 10; dx++) {
    CHECK(shape_cover(&s, (ek_vec2_t){ 50.0f + (f32)dx * 0.1f, 35.8f }, false, arena) < 0.01f);
    CHECK(shape_cover(&s, (ek_vec2_t){ 50.0f + (f32)dx * 0.1f, 80.2f }, false, arena) < 0.01f);
  }
  CHECK(shape_cover(&s, (ek_vec2_t){ 50, 58 }, false, arena) > 0.99f);
  // Even-odd: a circle inside a circle, both one way round.
  ek_shape_circle(&s, (ek_vec2_t){ 50, 58 }, 10);
  CHECK(ek_shape_contours(&s) == 2);
  CHECK(shape_cover(&s, (ek_vec2_t){ 50, 58 }, false, arena) > 0.99f);
  CHECK(shape_cover(&s, (ek_vec2_t){ 50, 58 }, true, arena) < 0.01f);
  CHECK(shape_cover(&s, (ek_vec2_t){ 50, 74 }, true, arena) > 0.99f);
  CHECK(ek_shape_contains(&s, (ek_vec2_t){ 50, 58 }, false) && !ek_shape_contains(&s, (ek_vec2_t){ 50, 58 }, true));
  CHECK(ek_shape_contains(&s, (ek_vec2_t){ 50, 74 }, true) && !ek_shape_contains(&s, (ek_vec2_t){ 80, 58 }, false));

  // SVG path data: relative and absolute commands, implicit lines, H/V, S/T, arcs, Z then more.
  ek_shape_reset(&s);
  CHECK(ek_shape_svg_path(&s, sp_str_lit("M10 10 h20 v20 H10 z m40 0 l10 0 10 10-10 10z M0,100 C0,90 20,90 20,100 S40,110 40,100 "
                                         "Q50,90 60,100 T80,100 A10 10 0 0 1 100 100 a5 5 0 1 0 10 0")));
  CHECK(ek_shape_contours(&s) == 3);
  ek_shape_contour(&s, 1, &first, &count, &closed);
  CHECK(closed && count == 4 && s.curves[first].p0.x == 50.0f && s.curves[first].p0.y == 10.0f); // m is from the closed start
  ek_shape_contour(&s, 2, &first, &count, &closed);
  CHECK(!closed && ek_absf(s.curves[first + count - 1u].p2.x - 110.0f) < 1e-3f && ek_absf(s.pen.y - 100.0f) < 1e-3f);
  CHECK(s.bounds.y <= 10.0f && s.bounds.x <= 0.0f);
  CHECK(!ek_shape_svg_path(&s, sp_str_lit("M0 0 L 10"))); // a missing number
  ek_shape_reset(&s);
  CHECK(ek_shape_svg_path(&s, sp_str_lit("M0 0 L 25e+01 1200e-02 L 1e99999999999999999999 0"))); // exponents of any length
  CHECK(ek_absf(s.curves[0].p2.x - 250.0f) < 1e-3f && ek_absf(s.curves[0].p2.y - 12.0f) < 1e-4f);
  ek_shape_reset(&s);
  CHECK(!ek_shape_svg_path(&s, sp_str_lit("12 L 3 4")));   // no command
  // Flattening: open contours keep both ends, closed ones don't repeat their first point.
  ek_shape_reset(&s);
  ek_vec2_t tri[3] = { { 0, 0 }, { 10, 0 }, { 0, 10 } };
  ek_shape_polygon(&s, tri, 3, true);
  CHECK(ek_shape_flatten(&s, 0, 0.1f, NULL, 0) == 3);
  ek_shape_polygon(&s, tri, 3, false);
  CHECK(ek_shape_flatten(&s, 1, 0.1f, NULL, 0) == 3);
  ek_curve_t fill[8];
  CHECK(ek_shape_fill_curves(&s, fill, 8) == 6); // the open one gets its closing line
  // Capacity: past it, curves drop and overflow says so.
  ek_shape_t tiny = ek_shape_make(arena, 2);
  ek_shape_polygon(&tiny, tri, 3, true);
  CHECK(tiny.overflow && tiny.curve_count == 2);

  // Colours.
  ek_color_t c;
  CHECK(ek_svg_color(sp_str_lit("#f80"), &c) && c.r == 255 && c.g == 136 && c.b == 0 && c.a == 255);
  CHECK(ek_svg_color(sp_str_lit("#11223344"), &c) && c.r == 0x11 && c.a == 0x44);
  CHECK(ek_svg_color(sp_str_lit("rgb(10, 20, 30)"), &c) && c.r == 10 && c.g == 20 && c.b == 30);
  CHECK(ek_svg_color(sp_str_lit("rgba(100%,0%,0%,0.5)"), &c) && c.r == 255 && c.a == 128);
  CHECK(ek_svg_color(sp_str_lit("RebeccaPurple"), &c) && c.r == 0x66 && c.g == 0x33 && c.b == 0x99);
  CHECK(ek_svg_color(sp_str_lit("yellowgreen"), &c) && c.r == 0x9a);
  CHECK(!ek_svg_color(sp_str_lit("notacolor"), &c));

  // Documents.
  const char *svg =
    "<?xml version='1.0'?><!DOCTYPE svg [ <!ENTITY x 'y'> ]><!-- a comment -->"
    "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='200' height='100' viewBox='0 0 100 50'>"
    "<defs><linearGradient id='g' x1='0' x2='1'><stop offset='0' stop-color='red'/><stop offset='1' stop-color='blue'/></linearGradient>"
    "<linearGradient id='h' xlink:href='#g' gradientTransform='rotate(90)'/>"
    "<rect id='r' width='10' height='10'/></defs>"
    "<rect x='10' y='10' width='20' height='10' fill='url(#g)'/>"
    "<g transform='translate(50 0) scale(2)' style='fill:#00ff00;stroke:black;stroke-width:1'>"
    "<circle cx='5' cy='5' r='5'/><use xlink:href='#r' x='10'/></g>"
    "<path d='M0 40 L100 40' stroke='#123456' stroke-width='3' stroke-linecap='round' stroke-dasharray='5,2' fill='none'/>"
    "<text x='0' y='0'>hi</text><rect width='5' height='5' fill='url(#h)' opacity='0.5'/>"
    "<rect width='5' height='5' display='none'/><g visibility='hidden'><rect width='5' height='5'/></g>"
    "</svg>";
  ek_svg_doc_t doc;
  sp_str_t err;
  CHECK(ek_svg_parse(sp_cstr_as_str(svg), arena, &doc, &err));
  CHECK(doc.width == 200.0f && doc.height == 100.0f && doc.view.width == 100.0f && doc.view.height == 50.0f);
  CHECK(doc.item_count == 5 && doc.skipped == 1); // the text is skipped; hidden and display:none draw nothing
  if (doc.item_count == 5) {
    const ek_svg_item_t *it = doc.items;
    // The gradient runs across the rect's own box: t = (x - 10) / 20.
    CHECK(it[0].fill.kind == EK_SVG_PAINT_LINEAR && it[0].fill.stop_count == 2);
    CHECK(ek_absf(it[0].fill.m.m[0] * 10.0f + it[0].fill.m.m[2]) < 1e-4f && ek_absf(it[0].fill.m.m[0] * 30.0f + it[0].fill.m.m[2] - 1.0f) < 1e-4f);
    CHECK(it[0].stroke.kind == EK_SVG_PAINT_NONE);
    // The group's circle: scaled by 2 and moved 50 (bounds 50..70), green fill, a black stroke 2 wide.
    CHECK(ek_absf(it[1].shape.bounds.x - 50.0f) < 0.5f && ek_absf(it[1].shape.bounds.width - 20.0f) < 1.5f);
    CHECK(it[1].fill.kind == EK_SVG_PAINT_COLOR && it[1].fill.color.g == 255 && it[1].stroke.kind == EK_SVG_PAINT_COLOR);
    CHECK(ek_absf(it[1].stroke_width - 2.0f) < 1e-4f);
    // <use> of a rect in <defs>, x = 10 in the group: at 50 + 2 * 10 = 70.
    CHECK(ek_absf(it[2].shape.bounds.x - 70.0f) < 1e-3f && ek_absf(it[2].shape.bounds.width - 20.0f) < 1e-3f);
    // The dashed line: no fill, round caps, its dashes.
    CHECK(it[3].fill.kind == EK_SVG_PAINT_NONE && it[3].cap == EK_SVG_CAP_ROUND && it[3].dash == 5.0f && it[3].gap == 2.0f);
    // A gradient through href (stops from g), turned: vertical now; opacity in its alpha.
    CHECK(it[4].fill.kind == EK_SVG_PAINT_LINEAR && it[4].fill.stop_count == 2 && it[4].fill.colors[0].a == 128);
    CHECK(ek_absf(it[4].fill.m.m[0]) < 1e-4f && ek_absf(it[4].fill.m.m[1] - 0.2f) < 1e-4f);
  }
  CHECK(!ek_svg_parse(sp_str_lit("not svg at all"), arena, &doc, &err) && err.len);
  // Every Twemoji test file parses and has something to draw.
  const char *files[] = { "1f600", "1f680", "2764", "1f308", "1f98a", "1f34e", "1f3ae", "1f30d" };
  for (u32 i = 0; i < EK_ARRAY_COUNT(files); i++) {
    c8 path[64];
    sp_str_r p = sp_fmt_buf(path, sizeof(path) - 1u, "tests/data/twemoji/{}.svg", sp_fmt_cstr(files[i]));
    sp_mem_slice_t file;
    if (p.err || ek_platform_file_read(NULL, arena, p.value, &file) != EK_OK) break; // the web
    CHECK(ek_svg_parse((sp_str_t){ (const c8 *)file.data, (u32)file.len }, arena, &doc, &err) && doc.item_count > 0 && !doc.skipped);
    CHECK(doc.view.width == 36.0f && doc.view.height == 36.0f);
  }
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// Colour emoji: Twemoji's COLRv0 font (test data).
static void test_color_font(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0)); // scratch arenas
  sp_mem_slice_t file;
  if (ek_platform_file_read(NULL, arena, sp_str_lit("tests/data/twemoji/Twemoji.Mozilla.ttf"), &file) != EK_OK) {
    ek_lane_enter(NULL);
    ek_lane_group_destroy(one);
    ek_arena_destroy(arena);
    return; // the web
  }
  ek_text_t *t = ek_text_create(arena);
  ek_font_h font = ek_text_font_load(t, file, sp_str_lit("twemoji"));
  CHECK(font.v != 0);
  u32 grin = ek_text_glyph_index(t, font, 0x1F600);
  CHECK(grin != 0);
  ek_glyph_layer_t layers[EK_TEXT_MAX_LAYERS];
  u32 n = ek_text_glyph_layers(t, font, grin, layers, EK_TEXT_MAX_LAYERS);
  CHECK(n >= 3 && n <= EK_TEXT_MAX_LAYERS);
  bool yellow = false;
  for (u32 i = 0; i < n && i < EK_TEXT_MAX_LAYERS; i++) {
    yellow |= !layers[i].foreground && layers[i].color.r > 200 && layers[i].color.g > 150 && layers[i].color.b < 120;
    ek_glyph_outline_t o;
    CHECK(ek_text_glyph_outline(t, font, layers[i].glyph, arena, &o) && o.curve_count > 0);
  }
  CHECK(yellow); // the face
  // An ordinary glyph has no layers; a font without COLR neither.
  CHECK(ek_text_glyph_layers(t, font, 0, layers, EK_TEXT_MAX_LAYERS) == 0);
  // Shaping a ZWJ family and a flag gives one glyph each, both coloured.
  ek_shaped_t shaped;
  CHECK(ek_text_shape(t, font, sp_str_lit("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xF0\x9F\x87\xA7\xF0\x9F\x87\xB7"),
                      EK_TEXT_DIR_AUTO, &shaped));
  u32 drawn = 0;
  for (u32 i = 0; i < shaped.glyph_count; i++) {
    if (ek_text_glyph_layers(t, font, shaped.glyphs[i].glyph, layers, EK_TEXT_MAX_LAYERS)) drawn++;
  }
  CHECK(drawn == 2);
  ek_text_destroy(t);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// UI core, without a window: a monospace measurer (8 px a character, 16 px a
// line, greedy word wrapping) and scripted input.

static ek_vec2_t ui_measure(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  (void)user;
  (void)font;
  (void)size;
  f32 widest = 0.0f, line = 0.0f;
  u32 lines = 1;
  u32 i = 0;
  while (i < text.len) {
    u32 j = i;
    while (j < text.len && text.data[j] != ' ') j++;
    f32 word = 8.0f * (f32)(j - i);
    if (line > 0.0f && wrap > 0.0f && line + 8.0f + word > wrap) {
      widest = EK_MAX(widest, line);
      line = word;
      lines++;
    } else {
      line += (line > 0.0f ? 8.0f : 0.0f) + word;
    }
    i = j + 1u;
  }
  widest = EK_MAX(widest, line);
  return (ek_vec2_t){ widest, 16.0f * (f32)lines };
}

static ek_ui_input_t ui_input(f32 mx, f32 my) {
  return (ek_ui_input_t){ .mouse = { mx, my }, .dt = 1.0f / 60.0f, .size = { 800, 600 }, .scale = 1.0f };
}

static ek_rect_t ui_rect_of(ek_ui_t *ui, ek_ui_box_t *box) {
  const ek_ui_draw_item_t *items;
  u32 n = ek_ui_draw_items(ui, &items);
  for (u32 i = 0; i < n; i++) {
    if (items[i].box == box) return items[i].rect;
  }
  return (ek_rect_t){ -1, -1, -1, -1 };
}

static bool ui_rect_is(ek_rect_t r, f32 x, f32 y, f32 w, f32 h) {
  return r.x == x && r.y == y && r.width == w && r.height == h;
}

// Boxes between frames: kept while they are built, gone after a frame without, and a full pool draws what fits.
static void test_ui_pool(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_input_t in = ui_input(0, 0);
  for (u32 f = 0; f < 12; f++) {
    ek_ui_frame_begin(ui, &in);
    bool there = f != 6 && f != 7;
    if (there) {
      ek_ui_box_t *kept = ek_ui_box_begin(ui, sp_str_lit("kept"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(50), .height = EK_UI_FIXED(10) });
      for (u32 i = 0; i < f % 3u; i++) { // unkeyed boxes come and go around it
        ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(5), .height = EK_UI_FIXED(5) });
        ek_ui_box_end(ui);
      }
      ek_ui_box_end(ui);
      CHECK(ek_ui_box_state(kept).frames == (f < 6 ? f + 1u : f - 7u));
      ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("text"), NULL, NULL);
    }
    ek_ui_frame_end(ui);
    const ek_ui_draw_item_t *items;
    u32 n = ek_ui_draw_items(ui, &items);
    CHECK(n == (there ? 2u + f % 3u : 0u));
    if (there) CHECK(ui_rect_is(items[0].rect, 0, 0, 50, 10) && ui_rect_is(items[n - 1u].rect, 0, 10, 32, 16));
  }
  // More than the pool holds, floating ones among them, twice; then a small frame again.
  for (u32 f = 0; f < 3; f++) {
    u32 count = f < 2 ? EK_UI_MAX_BOXES + 500u : 3u;
    ek_ui_frame_begin(ui, &in);
    EK_UI_BOX(ui, "col", .direction = EK_UI_COLUMN) {
      for (u32 i = 0; i < count; i++) {
        bool floats = i % 100u == 99u;
        ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(4), .height = EK_UI_FIXED(1),
          .floating = { .kind = floats ? EK_UI_FLOAT_PARENT : EK_UI_FLOAT_NONE } });
        ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("x"), NULL, NULL);
        ek_ui_box_end(ui);
      }
    }
    ek_ui_frame_end(ui);
    const ek_ui_draw_item_t *items;
    u32 n = ek_ui_draw_items(ui, &items);
    // All but the root (and, the first time, "kept": it leaves the pool when the next frame begins).
    CHECK(n == (f == 0 ? EK_UI_MAX_BOXES - 2u : f == 1 ? EK_UI_MAX_BOXES - 1u : 7u));
  }
  // A whole line, then cut with "…" in a narrow box, under a parent the box floats against.
  ek_ui_frame_begin(ui, &in);
  ek_ui_box_t *panel = ek_ui_box_begin(ui, sp_str_lit("panel"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(200), .height = EK_UI_FIXED(100) });
  ek_ui_box_t *cut = ek_ui_text_box(ui, sp_str_lit("cut"), sp_str_lit("abcdefghij"), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(48), .flags = EK_UI_ELLIPSIS });
  ek_ui_box_t *over = ek_ui_box_begin(ui, sp_str_lit("over"), &(ek_ui_box_desc_t){ .width = EK_UI_PERCENT(0.5f), .height = EK_UI_PERCENT(0.1f),
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM, .offset = { -5, -5 } } });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_frame_end(ui);
  CHECK(ui_rect_is(ui_rect_of(ui, panel), 0, 0, 200, 100));
  CHECK(ui_rect_is(ui_rect_of(ui, over), 95, 85, 100, 10));
  const ek_ui_draw_item_t *items;
  u32 n = ek_ui_draw_items(ui, &items);
  for (u32 i = 0; i < n; i++) {
    if (items[i].box == cut) CHECK(items[i].text.len < 10u && sp_str_ends_with(items[i].text, sp_str_lit("\xE2\x80\xA6")));
  }
}

static void test_ui(u32 *failures) {
  // Our exp2 (the UI's easing uses it): known values (no pow here, it is a JS import on wasm), x and -x
  // multiply to 1, and it only grows.
  const f32 known[][2] = { { 0.5f, 1.41421356f }, { -0.25f, 0.840896415f }, { 3.7f, 12.9960383f }, { -10.1f, 0.000911162756f } };
  for (u32 i = 0; i < EK_ARRAY_COUNT(known); i++) CHECK(ek_absf(ek_exp2f(known[i][0]) - known[i][1]) <= known[i][1] * 1e-5f);
  f32 prev = 0.0f;
  for (f32 x = -20.0f; x <= 20.0f; x += 0.37f) {
    CHECK(ek_absf(ek_exp2f(x) * ek_exp2f(-x) - 1.0f) <= 2e-5f);
    CHECK(ek_exp2f(x) > prev);
    prev = ek_exp2f(x);
  }
  CHECK(ek_exp2f(-200.0f) == 0.0f && ek_exp2f(0.0f) == 1.0f && ek_exp2f(3.0f) == 8.0f);

  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0)); // scratch arenas
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_theme_t theme = ek_ui_theme_dark();
  theme.animation = 0.0f; // states jump: easier to check
  ek_ui_set_theme(ui, &theme);

  // A row: padding, gap, fixed children, a grower taking what's left; a percent child; centred across.
  ek_ui_input_t in = ui_input(0, 0);
  ek_ui_frame_begin(ui, &in);
  ek_ui_box_t *row = ek_ui_box_begin(ui, sp_str_lit("row"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(400), .height = EK_UI_FIXED(100), .padding = EK_UI_PAD(10), .gap = 5, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_box_t *a = ek_ui_box_begin(ui, sp_str_lit("a"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(50), .height = EK_UI_FIXED(20) });
  ek_ui_box_end(ui);
  ek_ui_box_t *g = ek_ui_box_begin(ui, sp_str_lit("g"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW() });
  ek_ui_box_end(ui);
  ek_ui_box_t *p = ek_ui_box_begin(ui, sp_str_lit("p"), &(ek_ui_box_desc_t){ .width = EK_UI_PERCENT(0.25f), .height = EK_UI_FIXED(40) });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_frame_end(ui);
  CHECK(ui_rect_is(ui_rect_of(ui, row), 0, 0, 400, 100));
  CHECK(ui_rect_is(ui_rect_of(ui, a), 10, 40, 50, 20));   // centred across: (80 - 20) / 2 + 10
  CHECK(ui_rect_is(ui_rect_of(ui, p), 295, 30, 95, 40));  // a quarter of the 380 content
  ek_rect_t gr = ui_rect_of(ui, g);
  CHECK(gr.x == 65 && gr.y == 10 && gr.width == 225 && gr.height == 80); // 380 - 50 - 95 - 2 gaps; grows across too

  // Growers even out, a max caps one; overflow shrinks text to its longest word, which wraps.
  ek_ui_frame_begin(ui, &in);
  ek_ui_box_begin(ui, sp_str_lit("row2"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(300), .direction = EK_UI_ROW });
  ek_ui_box_t *g1 = ek_ui_box_begin(ui, sp_str_lit("g1"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW() });
  ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("abcdefgh"), NULL, NULL); // 64 wide
  ek_ui_box_end(ui);
  ek_ui_box_t *g2 = ek_ui_box_begin(ui, sp_str_lit("g2"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW() });
  ek_ui_box_end(ui);
  ek_ui_box_t *g3 = ek_ui_box_begin(ui, sp_str_lit("g3"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(.max = 40) });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_box_begin(ui, sp_str_lit("col"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(100), .direction = EK_UI_COLUMN });
  ek_ui_box_t *para = ek_ui_text_box(ui, sp_str_lit("para"), sp_str_lit("aa bbbb cc dddddd e"), NULL, NULL); // 152 wide in one line
  ek_ui_box_end(ui);
  ek_ui_frame_end(ui);
  CHECK(ui_rect_of(ui, g3).width == 40);
  CHECK(ui_rect_of(ui, g1).width == 130 && ui_rect_of(ui, g2).width == 130); // (300 - 40) / 2 each: evened out past g1's 64
  ek_rect_t pr = ui_rect_of(ui, para);
  CHECK(pr.width == 100 && pr.height == 32); // "aa bbbb cc" (80) and "dddddd e" (64): two lines

  // Floating: attached to the parent's bottom right, drawn after the flow.
  ek_ui_frame_begin(ui, &in);
  ek_ui_box_t *host = ek_ui_box_begin(ui, sp_str_lit("host"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(200), .height = EK_UI_FIXED(100), .padding = EK_UI_PAD(20) });
  ek_ui_box_t *fl = ek_ui_box_begin(ui, sp_str_lit("float"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(30), .height = EK_UI_FIXED(10),
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_RIGHT_BOTTOM, .offset = { 5, 6 } } });
  ek_ui_box_end(ui);
  ek_ui_box_t *after = ek_ui_box_begin(ui, sp_str_lit("after"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10) });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_frame_end(ui);
  CHECK(ui_rect_is(ui_rect_of(ui, fl), 205, 106, 30, 10));
  CHECK(ui_rect_is(ui_rect_of(ui, after), 20, 20, 10, 10)); // the float takes no room in the flow
  const ek_ui_draw_item_t *items;
  u32 n = ek_ui_draw_items(ui, &items);
  CHECK(n == 3 && items[0].box == host && items[1].box == after && items[2].box == fl);

  // Signals: hover, press, click, from the last layout; a checkbox toggles.
  bool on = false;
  ek_ui_signal_t sig = {0};
  for (u32 frame = 0; frame < 6; frame++) {
    in = ui_input(frame >= 1 ? 30.0f : 700.0f, 12.0f); // over the button from frame 1
    in.mouse_pressed[0] = frame == 2;
    in.mouse_down[0] = frame == 2 || frame == 3;
    in.mouse_released[0] = frame == 4;
    ek_ui_frame_begin(ui, &in);
    sig = ek_ui_button(ui, sp_str_lit("OK"));
    ek_ui_checkbox(ui, sp_str_lit("toggle##t"), &on);
    ek_ui_frame_end(ui);
    if (frame == 0) CHECK(!sig.hovered);
    if (frame == 1) CHECK(sig.hovered && !sig.pressed);
    if (frame == 2) CHECK(sig.pressed && sig.down && !sig.clicked);
    if (frame == 4) CHECK(sig.released && sig.clicked);
    if (frame == 5) CHECK(sig.hovered && !sig.clicked && !sig.down);
  }
  CHECK(!on);
  // Click the checkbox (below the button in the root column).
  for (u32 frame = 0; frame < 3; frame++) {
    in = ui_input(10.0f, 36.0f); // the checkbox: under the 24-pixel button
    in.mouse_pressed[0] = in.mouse_down[0] = frame == 1;
    in.mouse_released[0] = frame == 2;
    ek_ui_frame_begin(ui, &in);
    ek_ui_button(ui, sp_str_lit("OK"));
    ek_ui_signal_t c = ek_ui_checkbox(ui, sp_str_lit("toggle##t"), &on);
    ek_ui_frame_end(ui);
    if (frame == 2) CHECK(c.clicked && c.changed);
  }
  CHECK(on);
  // Double clicks: two clicks soon after each other; a drag's end is no first click.
  for (u32 frame = 0; frame < 8; frame++) {
    in = ui_input(frame >= 2 ? 22.0f : 10.0f, 12.0f); // press at 10, drag to 22, then click twice at 22
    in.mouse_pressed[0] = frame == 1 || frame == 4 || frame == 6;
    in.mouse_down[0] = frame == 1 || frame == 2 || frame == 4 || frame == 6;
    in.mouse_released[0] = frame == 3 || frame == 5 || frame == 7;
    ek_ui_frame_begin(ui, &in);
    sig = ek_ui_button(ui, sp_str_lit("OK"));
    ek_ui_checkbox(ui, sp_str_lit("toggle##t"), &on);
    ek_ui_frame_end(ui);
    if (frame == 3) CHECK(sig.released && !sig.double_clicked);
    if (frame == 5) CHECK(sig.clicked && !sig.double_clicked);
    if (frame == 7) CHECK(sig.clicked && sig.double_clicked);
  }

  // State lives while the box is built: a collapsing section stays open; skip a frame and it resets.
  for (u32 frame = 0; frame < 4; frame++) {
    in = ui_input(20.0f, 10.0f);
    in.mouse_pressed[0] = in.mouse_down[0] = frame == 1;
    in.mouse_released[0] = frame == 2;
    ek_ui_frame_begin(ui, &in);
    bool open = ek_ui_collapsing(ui, sp_str_lit("Section"), false);
    ek_ui_frame_end(ui);
    if (frame == 0) CHECK(!open);
    if (frame == 3) CHECK(open);
  }
  in = ui_input(500.0f, 500.0f);
  ek_ui_frame_begin(ui, &in);
  ek_ui_frame_end(ui); // not built: gone after the next begin
  ek_ui_frame_begin(ui, &in);
  CHECK(!ek_ui_collapsing(ui, sp_str_lit("Section"), false));
  ek_ui_frame_end(ui);

  // Scrolling: the wheel over a box that scrolls moves its children, within the overflow.
  ek_ui_box_t *list = NULL, *first = NULL;
  for (u32 frame = 0; frame < 40; frame++) {
    in = ui_input(50.0f, 50.0f);
    if (frame == 2) in.wheel.y = -10.0f; // far past the end
    ek_ui_frame_begin(ui, &in);
    list = ek_ui_box_begin(ui, sp_str_lit("list"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(100), .height = EK_UI_FIXED(100), .direction = EK_UI_COLUMN, .scroll_y = true });
    for (u32 i = 0; i < 10; i++) {
      ek_ui_box_t *item = ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(30) });
      if (!i) first = item;
      ek_ui_box_end(ui);
    }
    ek_ui_box_end(ui);
    ek_ui_frame_end(ui);
  }
  CHECK(ek_ui_box_state(list).scroll.y == 200.0f);    // 300 of items, 100 shown
  CHECK(ui_rect_of(ui, first).y == -200.0f);
  CHECK(ui_rect_of(ui, first).width == 100.0f);       // growing across, not squeezed

  // A text field: focus by click, type, move, delete, select all and cut.
  c8 buf[32] = "ab";
  bool cut = false;
  for (u32 frame = 0; frame < 8; frame++) {
    in = ui_input(30.0f, 10.0f);
    in.mouse_pressed[0] = in.mouse_down[0] = frame == 1;
    in.mouse_released[0] = frame == 2;
    if (frame == 3) in.text = sp_str_lit("cd");
    if (frame == 4) in.keys = EK_UI_KEY_LEFT;
    if (frame == 5) in.keys = EK_UI_KEY_BACKSPACE;
    if (frame == 6) in.keys = EK_UI_KEY_SELECT_ALL | EK_UI_KEY_CUT;
    ek_ui_frame_begin(ui, &in);
    ek_ui_signal_t f = ek_ui_text_field(ui, sp_str_lit("name"), buf, sizeof(buf));
    ek_ui_frame_end(ui);
    if (frame == 3) CHECK(f.focused && f.changed && sp_str_equal(sp_cstr_as_str(buf), sp_str_lit("abcd")));
    if (frame == 5) CHECK(sp_str_equal(sp_cstr_as_str(buf), sp_str_lit("abd")));
    if (frame == 6) cut = sp_str_equal(ek_ui_clipboard_out(ui), sp_str_lit("abd")); // frame memory: read it now
  }
  CHECK(cut && buf[0] == 0);
  CHECK(ek_ui_wants_keyboard(ui));

  // A drag typed into: double click, type, Enter applies (clamped); Escape, or text that isn't a number, keeps it.
  ek_ui_frame_begin(ui, &(ek_ui_input_t){ .mouse = { 700, 500 }, .dt = 1.0f / 60.0f, .size = { 800, 600 }, .scale = 1.0f,
                                          .mouse_pressed = { true }, .mouse_down = { true } }); // a click away: no field has the keyboard
  ek_ui_frame_end(ui);
  struct { const char *text; u32 keys; s32 want; } typed[] = {
    { "250", EK_UI_KEY_ENTER, 250 }, { "99999", EK_UI_KEY_ENTER, 1000 }, { "7", 0, 1000 }, { "4x", EK_UI_KEY_ENTER, 1000 },
  };
  s32 ms = 100;
  for (u32 k = 0; k < EK_ARRAY_COUNT(typed); k++) {
    bool opened = false;
    for (u32 frame = 0; frame < 9; frame++) {
      in = ui_input(30.0f, 10.0f);
      in.mouse_pressed[0] = in.mouse_down[0] = frame == 1 || frame == 3;
      in.mouse_released[0] = frame == 2 || frame == 4;
      if (frame == 6) in.text = sp_cstr_as_str(typed[k].text);
      if (frame == 7) {
        in.keys = typed[k].keys;
        if (!typed[k].keys) in.nav = EK_UI_NAV_CANCEL; // Escape
      }
      ek_ui_frame_begin(ui, &in);
      ek_ui_drag_s32(ui, sp_str_lit("##ms"), &ms, 1.0f, 1, 1000);
      if (frame == 5) opened = ek_ui_wants_keyboard(ui);
      ek_ui_frame_end(ui);
    }
    CHECK(opened);
    CHECK(ms == typed[k].want);
  }

  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// UI v2 pieces, by scripted frames: the keyboard and pad focus, popups, tabs
// switched by the shoulders, docking from code, a text area and its undo.
typedef struct {
  ek_ui_t *ui;
  ek_ui_input_t in;
} ui_run_t;

static void ui_step(ui_run_t *r, u32 nav, u32 keys) {
  r->in.nav = nav;
  r->in.keys = keys;
  r->in.text = (sp_str_t){0};
  r->in.mouse_pressed[0] = r->in.mouse_released[0] = r->in.mouse_down[0] = false;
}

// Animation (anim/ek_anim.c) and morphs (vector/ek_morph.c): easings meet their ends, timelines place
// their steps, arcs end where they aim, morphs give their ends exactly and keep a contour's winding on the way,
// partial outlines are the share of the length they say.
static f32 test_shape_area(const ek_shape_t *s, u32 contour) {
  ek_vec2_t p[1024];
  u32 n = ek_shape_flatten(s, contour, 0.01f, p, 1024);
  f32 a = 0.0f;
  for (u32 i = 0; i < n; i++) a += p[i].x * p[(i + 1u) % n].y - p[(i + 1u) % n].x * p[i].y;
  return a * 0.5f;
}

static f32 test_shape_length(const ek_shape_t *s) {
  f32 len = 0.0f;
  for (u32 c = 0; c < ek_shape_contours(s); c++) {
    ek_vec2_t p[2048];
    u32 first, count;
    bool closed;
    ek_shape_contour(s, c, &first, &count, &closed);
    u32 n = ek_shape_flatten(s, c, 0.01f, p, 2048);
    for (u32 i = 0; i + 1u < n + (closed ? 1u : 0u); i++) len += ek_vec2_length((ek_vec2_t){ p[(i + 1u) % n].x - p[i].x, p[(i + 1u) % n].y - p[i].y });
  }
  return len;
}

static bool curves_same(const ek_shape_t *a, const ek_shape_t *b) { // by value: a copy may leave the padding out
  bool same = a->curve_count == b->curve_count;
  for (u32 i = 0; same && i < a->curve_count; i++) same = EK_MEM_EQ(&a->curves[i].p0, &b->curves[i].p0, 24) && a->curves[i].line == b->curves[i].line;
  return same;
}

static void test_anim(u32 *failures) {
  for (u32 k = 0; k < EK_EASE_COUNT; k++) {
    f32 end = k == EK_EASE_THERE_AND_BACK ? 0.0f : 1.0f;
    CHECK(ek_absf(ek_ease((ek_ease_t)k, 0.0f)) < 1e-5f && ek_absf(ek_ease((ek_ease_t)k, 1.0f) - end) < 1e-4f);
    CHECK(ek_ease((ek_ease_t)k, -3.0f) == ek_ease((ek_ease_t)k, 0.0f) && ek_ease((ek_ease_t)k, 7.0f) == ek_ease((ek_ease_t)k, 1.0f));
  }
  // The ones without overshoot only rise.
  const ek_ease_t rising[] = { EK_EASE_LINEAR, EK_EASE_SMOOTH, EK_EASE_IN_OUT_CUBIC, EK_EASE_OUT_EXPO, EK_EASE_IN_OUT_SINE, EK_EASE_OUT_QUART };
  for (u32 r = 0; r < EK_ARRAY_COUNT(rising); r++) {
    f32 prev = -1.0f;
    for (u32 i = 0; i <= 100; i++) {
      f32 v = ek_ease(rising[r], (f32)i / 100.0f);
      CHECK(v >= prev - 1e-6f);
      prev = v;
    }
  }
  CHECK(ek_absf(ek_ease(EK_EASE_SMOOTH, 0.5f) - 0.5f) < 1e-5f && ek_ease(EK_EASE_OUT_BACK, 0.7f) > 1.0f);
  CHECK(ek_absf(ek_ease(EK_EASE_THERE_AND_BACK, 0.5f) - 1.0f) < 1e-5f);
  // Timelines: play 1 s, wait 0.5, two together (2 and 1 s), then 1 s; staggered parts.
  f32 times[] = { 0.5f, 1.25f, 2.5f, 3.75f, 4.0f };
  for (u32 i = 0; i < EK_ARRAY_COUNT(times); i++) {
    ek_timeline_t tl = ek_timeline(times[i]);
    f32 a = ek_timeline_play(&tl, 1.0f, EK_EASE_LINEAR);
    ek_timeline_wait(&tl, 0.5f);
    ek_timeline_together(&tl);
    f32 b = ek_timeline_play(&tl, 2.0f, EK_EASE_LINEAR);
    f32 c = ek_timeline_play(&tl, 1.0f, EK_EASE_LINEAR);
    ek_timeline_then(&tl);
    f32 d = ek_timeline_play(&tl, 1.0f, EK_EASE_LINEAR);
    CHECK(ek_absf(ek_timeline_end(&tl) - 4.5f) < 1e-5f);
    if (i == 0) CHECK(a == 0.5f && b == 0.0f && d == 0.0f);
    if (i == 1) CHECK(a == 1.0f && b == 0.0f && c == 0.0f);
    if (i == 2) CHECK(ek_absf(b - 0.5f) < 1e-6f && c == 1.0f && d == 0.0f);
    if (i == 3) CHECK(b == 1.0f && ek_absf(d - 0.25f) < 1e-6f);
    if (i == 4) CHECK(ek_absf(d - 0.5f) < 1e-6f);
  }
  ek_timeline_t lt = ek_timeline(1.0f);
  CHECK(ek_timeline_lagged(&lt, 1.0f, 0.5f, 0, 3, EK_EASE_LINEAR) == 1.0f && ek_timeline_lagged(&lt, 1.0f, 0.5f, 1, 3, EK_EASE_LINEAR) == 0.5f &&
        ek_timeline_lagged(&lt, 1.0f, 0.5f, 2, 3, EK_EASE_LINEAR) == 0.0f);
  ek_timeline_lag_end(&lt, 1.0f, 0.5f, 3);
  CHECK(ek_absf(ek_timeline_end(&lt) - 2.0f) < 1e-6f);
  // Arcs end where they aim, bending off the line; colours keep their ends.
  ek_vec2_t pa = { 10, 20 }, pb = { 110, 60 };
  for (f32 deg = -270.0f; deg <= 270.0f; deg += 45.0f) {
    ek_vec2_t q = ek_tween_arc(pa, pb, 1.0f, deg), q0 = ek_tween_arc(pa, pb, 0.0f, deg);
    CHECK(ek_absf(q.x - pb.x) < 1e-2f && ek_absf(q.y - pb.y) < 1e-2f && ek_absf(q0.x - pa.x) < 1e-3f && ek_absf(q0.y - pa.y) < 1e-3f);
  }
  ek_vec2_t mid = ek_tween_arc(pa, pb, 0.5f, 90.0f);
  CHECK(ek_absf(mid.x - 60.0f) + ek_absf(mid.y - 40.0f) > 5.0f); // off the chord
  ek_color_t ca = EK_COLOR(10, 200, 30, 255), cb = EK_COLOR(250, 20, 90, 0);
  ek_color_t c0 = ek_tween_color(ca, cb, 0.0f), c1 = ek_tween_color(ca, cb, 1.0f), cm = ek_tween_color(ca, cb, 0.5f);
  CHECK(c0.r == 10 && c0.g == 200 && c1.r == 250 && c1.a == 0 && cm.a == 128 && cm.r > 130); // linear light: brighter than sRGB's middle

  // Morphs: a circle into a square (and a star with a hole into one without: a contour shrinks to a point).
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_shape_t circle = ek_shape_make(arena, 64), square = ek_shape_make(arena, 64);
  ek_shape_circle(&circle, (ek_vec2_t){ 100, 100 }, 50.0f);
  ek_shape_rect(&square, (ek_rect_t){ 60, 60, 80, 80 }, 0.0f);
  ek_morph_t m = ek_morph_make(arena, &circle, &square, 32);
  CHECK(m.pairs == 1 && m.samples == 32);
  ek_shape_t out = ek_shape_make(arena, ek_morph_capacity(&m));
  ek_morph_shape(&m, 0.0f, &out);
  CHECK(curves_same(&out, &circle));
  ek_morph_shape(&m, 1.0f, &out);
  CHECK(curves_same(&out, &square));
  f32 sign = test_shape_area(&circle, 0) > 0.0f ? 1.0f : -1.0f;
  for (u32 i = 1; i < 10; i++) {
    ek_morph_shape(&m, (f32)i / 10.0f, &out);
    f32 area = test_shape_area(&out, 0);
    CHECK(area * sign > 4000.0f && ek_absf(area) < 8100.0f); // the circle's 7854 to the square's 6400, never turned inside out
  }
  ek_shape_t ring = ek_shape_make(arena, 64), disc = ek_shape_make(arena, 64);
  ek_shape_circle(&ring, (ek_vec2_t){ 0, 0 }, 40.0f);
  ek_shape_circle(&ring, (ek_vec2_t){ 0, 0 }, 20.0f);
  ek_shape_circle(&disc, (ek_vec2_t){ 0, 0 }, 40.0f);
  // The inner circle winds like the outer (nonzero: no hole), so it has no partner and folds into the
  // disc's outline (manimgl's align_points): no area left, every point on the outline, not a speck.
  ek_morph_t m2 = ek_morph_make(arena, &ring, &disc, 16);
  CHECK(m2.pairs == 2);
  ek_shape_t out2 = ek_shape_make(arena, ek_morph_capacity(&m2));
  ek_morph_shape(&m2, 0.5f, &out2);
  CHECK(ek_shape_contours(&out2) == 2 && ek_absf(test_shape_area(&out2, 1)) > 20.0f);
  ek_morph_shape(&m2, 0.99999f, &out2);
  CHECK(ek_shape_contours(&out2) == 2 && ek_absf(test_shape_area(&out2, 1)) < 0.5f);
  f32 worst = 0.0f;
  for (u32 k = 0; k < out2.curve_count; k++) {
    ek_vec2_t q = out2.curves[k].p2;
    worst = EK_MAX(worst, ek_absf(ek_sqrtf(q.x * q.x + q.y * q.y) - 40.0f));
  }
  CHECK(worst < 0.5f);
  // A real hole (wound against the outer) closes to its centre instead: a speck, then gone.
  ek_shape_t holed = ek_shape_make(arena, 64);
  ek_shape_circle(&holed, (ek_vec2_t){ 0, 0 }, 40.0f);
  bool ccw = test_shape_area(&holed, 0) > 0.0f;
  ek_shape_move(&holed, (ek_vec2_t){ -10, -10 });
  ek_shape_line(&holed, ccw ? (ek_vec2_t){ -10, 10 } : (ek_vec2_t){ 10, -10 });
  ek_shape_line(&holed, (ek_vec2_t){ 10, 10 });
  ek_shape_line(&holed, ccw ? (ek_vec2_t){ 10, -10 } : (ek_vec2_t){ -10, 10 });
  ek_shape_close(&holed);
  CHECK(test_shape_area(&holed, 1) * test_shape_area(&holed, 0) < 0.0f);
  ek_morph_t m3 = ek_morph_make(arena, &holed, &disc, 16);
  ek_shape_t out3 = ek_shape_make(arena, ek_morph_capacity(&m3));
  ek_morph_shape(&m3, 0.96f, &out3); // 0.8 units across
  CHECK(ek_shape_contours(&out3) == 2 && ek_absf(test_shape_area(&out3, 1)) < 1.0f); // the hole shrinking...
  ek_morph_shape(&m3, 0.999f, &out3);
  CHECK(ek_shape_contours(&out3) == 1); // ...and gone once it is a speck (under half a unit across)

  // Partial outlines: half of a square's length, open; all of it, closed.
  ek_shape_t part = ek_shape_make(arena, 32);
  ek_shape_partial(&square, 0.5f, 0.0f, &part);
  f32 first = 0.0f;
  u32 fc, cc;
  bool closed;
  ek_shape_contour(&part, 0, &fc, &cc, &closed);
  CHECK(!closed && ek_absf(test_shape_length(&part) - 160.0f) < 0.5f);
  ek_shape_partial(&square, 1.0f, 0.0f, &part);
  ek_shape_contour(&part, 0, &fc, &cc, &closed);
  CHECK(closed && ek_absf(test_shape_length(&part) - 320.0f) < 0.5f);
  ek_shape_partial(&ring, 0.5f, 1.0f, &part); // lag 1: the first contour whole, the second not begun
  CHECK(ek_shape_contours(&part) == 1);
  (void)first;
  ek_arena_destroy(arena);
}

// The controls for apps (ek_ui_controls.c): date math, the palette's matching, text cut with an ellipsis,
// toasts leaving on game time, a day picked with the mouse.
static void test_ui_apps(u32 *failures) {
  CHECK(ek_ui_weekday(2026, 11, 26) == 4 && ek_ui_weekday(2000, 1, 1) == 6 && ek_ui_weekday(2024, 2, 29) == 4);
  CHECK(ek_ui_month_days(2024, 2) == 29 && ek_ui_month_days(1900, 2) == 28 && ek_ui_month_days(2000, 2) == 29);
  CHECK(ek_ui_month_days(2026, 11) == 30 && ek_ui_month_days(2026, 12) == 31);
  s32 y = 2026;
  u32 m = 12;
  ek_ui_month_step(&y, &m, 1);
  CHECK(y == 2027 && m == 1);
  ek_ui_month_step(&y, &m, -2);
  CHECK(y == 2026 && m == 11);
  y = 0, m = 1;
  ek_ui_month_step(&y, &m, -1);
  CHECK(y == -1 && m == 12);
  // Letters in order, any case, spaces skipped; word starts and runs score more.
  CHECK(ek_ui_fuzzy(sp_str_lit("go comp"), sp_str_lit("Go to Components")) > 0);
  CHECK(ek_ui_fuzzy(sp_str_lit("go comp"), sp_str_lit("Compose a message")) < 0);
  CHECK(ek_ui_fuzzy(sp_str_lit("SET"), sp_str_lit("Go to Settings")) > 0);
  CHECK(ek_ui_fuzzy(sp_str_lit("set"), sp_str_lit("Settings")) > ek_ui_fuzzy(sp_str_lit("set"), sp_str_lit("Reset all")));
  CHECK(ek_ui_fuzzy(sp_str_lit(""), sp_str_lit("Anything")) == 0);

  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_theme_t theme = ek_ui_theme_dark();
  theme.animation = 0.0f;
  ek_ui_set_theme(ui, &theme);
  ek_ui_input_t in = ui_input(0, 0);

  // Ellipsis: 8 px a byte here, so "…" is 24: 50 px fit "abc…"; a wide box keeps it all; 10 px, nothing.
  ek_ui_frame_begin(ui, &in);
  ek_ui_box_t *cut = NULL, *whole = NULL, *none = NULL;
  EK_UI_BOX(ui, "c1", .width = EK_UI_FIXED(50)) cut = ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("abcdefghij"), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
  EK_UI_BOX(ui, "c2", .width = EK_UI_FIXED(200)) whole = ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("abcdefghij"), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
  EK_UI_BOX(ui, "c3", .width = EK_UI_FIXED(10)) none = ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("abcdefghij"), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
  ek_ui_frame_end(ui);
  CHECK(sp_str_equal(cut->text, sp_str_lit("abc\xE2\x80\xA6")) && ui_rect_of(ui, cut).width == 50);
  CHECK(sp_str_equal(whole->text, sp_str_lit("abcdefghij")));
  CHECK(none->text.len == 0);

  // Toasts: still there after a second, gone after their four (and the fade); a ninth pushes the first out.
  ek_ui_frame_begin(ui, &in);
  ek_ui_toast(ui, sp_str_lit("saved"), EK_UI_TONE_GOOD);
  ek_ui_frame_end(ui);
  for (u32 f = 0; f < 60; f++) {
    ek_ui_frame_begin(ui, &in);
    ek_ui_frame_end(ui);
  }
  CHECK(ui->toast_count == 1);
  for (u32 f = 0; f < 200; f++) {
    ek_ui_frame_begin(ui, &in);
    ek_ui_frame_end(ui);
  }
  CHECK(ui->toast_count == 0);
  ek_ui_frame_begin(ui, &in);
  for (u32 i = 0; i < 9; i++) {
    c8 t[4] = { (c8)('1' + i), 0 };
    ek_ui_toast(ui, sp_cstr_as_str(t), EK_UI_TONE_INFO);
  }
  ek_ui_frame_end(ui);
  CHECK(ui->toast_count == EK_UI_TOASTS && ui->toasts[0].text[0] == '2' && ui->toasts[EK_UI_TOASTS - 1u].text[0] == '9');
  ui->toast_count = 0;

  // The calendar: November 2026 starts on a Sunday, so six days of October lead; a click on the 30th cell picks the 24th.
  ek_date_t date = { .year = 2026, .month = 11, .day = 17 }, today = date;
  ek_rect_t day24 = {0};
  bool picked = false;
  for (u32 f = 0; f < 4; f++) {
    in = ui_input(day24.x + day24.width * 0.5f, day24.y + day24.height * 0.5f);
    in.mouse_pressed[0] = in.mouse_down[0] = f == 2;
    in.mouse_released[0] = f == 3;
    ek_ui_frame_begin(ui, &in);
    picked |= ek_ui_calendar(ui, sp_str_lit("cal"), &date, today);
    ek_ui_frame_end(ui);
    const ek_ui_draw_item_t *items;
    u32 n = ek_ui_draw_items(ui, &items), k = 0;
    for (u32 i = 0; i < n; i++) {
      if (items[i].kind != EK_UI_KIND_DAY) continue;
      if (k++ == 29) day24 = items[i].rect;
    }
  }
  CHECK(picked && date.year == 2026 && date.month == 11 && date.day == 24 && date.weekday == 2);

  // Paste: the host hands the clipboard over after the frame begins (the frame arena it is copied into is
  // cleared there); it lasts that frame only, so a later paste key with nothing handed over inserts nothing.
  c8 field[32] = "ab";
  in = ui_input(0, 0);
  ek_ui_frame_begin(ui, &in);
  ek_ui_text_field(ui, sp_str_lit("paste"), field, sizeof(field));
  ek_ui_frame_end(ui);
  ui->focus = ek_ui_key(ui, sp_str_lit("paste"));
  ui->caret = ui->anchor = 2;
  for (u32 f = 0; f < 2; f++) {
    in = ui_input(0, 0);
    in.keys = EK_UI_KEY_PASTE;
    ek_ui_frame_begin(ui, &in);
    if (f == 0) {
      c8 clip[8] = "xyz";
      ek_ui_set_clipboard_in(ui, sp_cstr_as_str(clip));
      clip[0] = 0; // the UI kept its own copy
    }
    ek_ui_text_field(ui, sp_str_lit("paste"), field, sizeof(field));
    ek_ui_frame_end(ui);
  }
  CHECK(sp_str_equal(sp_cstr_as_str(field), sp_str_lit("abxyz")));
}

static void test_ui_nav(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_theme_t theme = ek_ui_theme_dark();
  theme.animation = 0.0f;
  ek_ui_set_theme(ui, &theme);
  ui_run_t r = { ui, ui_input(700, 500) };

  // Spatial and Tab navigation over a column of buttons; the disabled one is skipped; Enter clicks. (A first
  // frame lays them out: navigation moves over the last layout, like the mouse.)
  u32 steps[] = { 0, EK_UI_NAV_DOWN, EK_UI_NAV_DOWN, EK_UI_NAV_DOWN, EK_UI_NAV_UP, EK_UI_NAV_NEXT, EK_UI_NAV_ACTIVATE };
  u32 expect_focus[] = { 3, 0, 2, 2, 0, 2, 2 }; // none, A, C (past disabled B), C (the end), A, C (Tab), C
  bool clicked_c = false;
  for (u32 f = 0; f < EK_ARRAY_COUNT(steps) * 2u; f++) {
    ui_step(&r, f % 2 == 0 ? steps[f / 2] : 0u, 0);
    ek_ui_frame_begin(ui, &r.in);
    ek_ui_signal_t s[3];
    s[0] = ek_ui_button(ui, sp_str_lit("A"));
    EK_UI_DISABLED_IF(ui, true) s[1] = ek_ui_button(ui, sp_str_lit("B"));
    s[2] = ek_ui_button(ui, sp_str_lit("C"));
    ek_ui_frame_end(ui);
    if (s[2].clicked) clicked_c = true;
    if (f % 2 == 1) {
      u32 want = expect_focus[f / 2];
      for (u32 i = 0; i < 3; i++) CHECK(s[i].focused == (i == want));
    }
  }
  CHECK(clicked_c);

  // A popup: opened from code, closed by Escape (cancel); opened again, closed by a press outside it.
  for (u32 round = 0; round < 2; round++) {
    for (u32 f = 0; f < 4; f++) {
      ui_step(&r, f == 2 && round == 0 ? EK_UI_NAV_CANCEL : 0u, 0);
      r.in.mouse = (ek_vec2_t){ 700, 500 };
      r.in.mouse_pressed[0] = r.in.mouse_down[0] = f == 2 && round == 1;
      ek_ui_frame_begin(ui, &r.in);
      if (f == 0) ek_ui_popup_open(ui, sp_str_lit("pop"), &(ek_ui_popup_t){ .anchor = { 10, 10, 100, 20 } });
      bool open = ek_ui_popup_begin(ui, sp_str_lit("pop"));
      if (open) {
        ek_ui_label(ui, sp_str_lit("inside"));
        ek_ui_popup_end(ui);
      }
      ek_ui_frame_end(ui);
      if (f <= 1) CHECK(open);
      if (f == 3) CHECK(!open && !ek_ui_popup_is_open(ui, sp_str_lit("pop")));
    }
  }

  // Tabs: with the focus on a button beside the bar (a settings panel's Back), the shoulder switches tabs and
  // the focus goes to the new tab; once more wraps around to the first.
  u32 shown[6] = {0};
  for (u32 f = 0; f < 6; f++) {
    ui_step(&r, f == 2 || f == 4 ? EK_UI_NAV_TAB_NEXT : 0u, 0);
    ek_ui_frame_begin(ui, &r.in);
    EK_UI_BOX(ui, "panel", .direction = EK_UI_COLUMN) {
      ek_ui_tab_bar_begin(ui, sp_str_lit("tabs"));
      if (ek_ui_tab(ui, sp_str_lit("one"), NULL)) { shown[f] = 1; ek_ui_tab_end(ui); }
      if (ek_ui_tab(ui, sp_str_lit("two"), NULL)) { shown[f] = 2; ek_ui_tab_end(ui); }
      ek_ui_tab_bar_end(ui);
      ek_ui_signal_t back = ek_ui_button(ui, sp_str_lit("Back"));
      if (f == 0) ek_ui_set_focus(ui, back.box);
      if (f == 1) CHECK(back.focused);
    }
    ek_ui_frame_end(ui);
  }
  CHECK(shown[0] == 1 && shown[2] == 1 && shown[3] == 2 && shown[5] == 1);
  // Pressing a later tab (the focus moved to it, then activated): every frame builds exactly one tab's content,
  // the new one from the frame after the press (it used to build both on the press, the panel jumping).
  u32 steps_tab[] = { EK_UI_NAV_RIGHT, 0, EK_UI_NAV_ACTIVATE, 0, 0 };
  u32 last_shown = 0;
  bool one_each = true;
  for (u32 f = 0; f < EK_ARRAY_COUNT(steps_tab); f++) {
    ui_step(&r, steps_tab[f], 0);
    ek_ui_frame_begin(ui, &r.in);
    u32 count = 0;
    EK_UI_BOX(ui, "panel", .direction = EK_UI_COLUMN) {
      ek_ui_tab_bar_begin(ui, sp_str_lit("tabs"));
      if (ek_ui_tab(ui, sp_str_lit("one"), NULL)) { count++; last_shown = 1; ek_ui_tab_end(ui); }
      if (ek_ui_tab(ui, sp_str_lit("two"), NULL)) { count++; last_shown = 2; ek_ui_tab_end(ui); }
      ek_ui_tab_bar_end(ui);
      ek_ui_button(ui, sp_str_lit("Back"));
    }
    ek_ui_frame_end(ui);
    if (count != 1) one_each = false;
  }
  CHECK(one_each && last_shown == 2);

  // Docking from code: B to the right of A takes 30% of the space; closing B gives A all of it.
  bool b_open = true;
  ek_rect_t ra = {0}, rb = {0};
  for (u32 f = 0; f < 6; f++) {
    ui_step(&r, 0, 0);
    ek_ui_frame_begin(ui, &r.in);
    if (f == 0) {
      ek_ui_dock_window(ui, sp_str_lit("ds"), sp_str_lit("A"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0.5f);
      ek_ui_dock_window(ui, sp_str_lit("ds"), sp_str_lit("B"), sp_str_lit("A"), EK_UI_DOCK_RIGHT, 0.3f);
    }
    ek_ui_dockspace(ui, sp_str_lit("ds"), &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(600), .height = EK_UI_FIXED(400) });
    ek_ui_box_t *ba = NULL, *bb = NULL;
    if (ek_ui_window_begin(ui, sp_str_lit("A"), &(ek_ui_window_t){0})) ba = ek_ui_box_begin(ui, sp_str_lit("a"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(10) }), ek_ui_box_end(ui);
    ek_ui_window_end(ui);
    if (ek_ui_window_begin(ui, sp_str_lit("B"), &(ek_ui_window_t){ .open = &b_open })) bb = ek_ui_box_begin(ui, sp_str_lit("b"), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(10) }), ek_ui_box_end(ui);
    ek_ui_window_end(ui);
    ek_ui_frame_end(ui);
    if (f == 2) {
      ra = ba ? ui_rect_of(ui, ba) : (ek_rect_t){0};
      rb = bb ? ui_rect_of(ui, bb) : (ek_rect_t){0};
      CHECK(ra.width > 0 && rb.width > 0 && rb.x > ra.x + ra.width);
      CHECK(ek_absf((rb.width + 20.0f) / 600.0f - 0.3f) < 0.06f); // its 30% (less padding and the splitter)
      b_open = false;
    }
    if (f == 5) CHECK(ba && !bb && ui_rect_of(ui, ba).width > 500.0f);
  }

  // Placing windows (drops): reordering a bar, moving into another panel (its emptied panel folds away),
  // a new panel at a boundary. Placed first and removed after, so the aimed-at node can't move away.
  {
    ek_ui_t *d = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
    u64 wa = ek_ui_key_global(sp_str_lit("A")).v, wb = ek_ui_key_global(sp_str_lit("B")).v, wc = ek_ui_key_global(sp_str_lit("C")).v;
    ek_ui_dock_window(d, sp_str_lit("s"), sp_str_lit("A"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(d, sp_str_lit("s"), sp_str_lit("B"), sp_str_lit("A"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(d, sp_str_lit("s"), sp_str_lit("C"), sp_str_lit("A"), EK_UI_DOCK_CENTER, 0);
    s32 leaf = ek_ui_dock_leaf_of(d, wa);
    CHECK(leaf >= 0 && d->dock[leaf].tab_count == 3);
    ek_ui_dock_place(d, wc, (u32)leaf, EK_UI_DOCK_CENTER, 0, 0, true); // C to the front
    CHECK(d->dock[leaf].tabs[0] == wc && d->dock[leaf].tabs[1] == wa && d->dock[leaf].tabs[2] == wb && d->dock[leaf].active == wc);
    ek_ui_dock_place(d, wa, (u32)leaf, EK_UI_DOCK_CENTER, 0, 3, false); // A to the end
    CHECK(d->dock[leaf].tabs[0] == wc && d->dock[leaf].tabs[1] == wb && d->dock[leaf].tabs[2] == wa);
    ek_ui_dock_place(d, wb, (u32)leaf, EK_UI_DOCK_RIGHT, 0.5f, -1, true); // B splits off to the right
    s32 lb = ek_ui_dock_leaf_of(d, wb), la = ek_ui_dock_leaf_of(d, wa);
    CHECK(lb >= 0 && la >= 0 && lb != la && d->dock[lb].tab_count == 1 && d->dock[la].tab_count == 2);
    s32 root = ek_ui_dock_root(d, ek_ui_key_global(sp_str_lit("s")).v, false);
    CHECK(root >= 0 && d->dock[root].split == 1);
    // C between the two (the boundary site): A's leaf | C | B.
    ek_ui_dock_place(d, wc, (u32)(d->dock[root].child[1] - 1u), EK_UI_DOCK_LEFT, 0.34f, -1, true);
    s32 lc = ek_ui_dock_leaf_of(d, wc);
    CHECK(lc >= 0 && lc != ek_ui_dock_leaf_of(d, wa) && lc != ek_ui_dock_leaf_of(d, wb));
    CHECK(d->dock[ek_ui_dock_leaf_of(d, wa)].tab_count == 1);
    // B into A's panel as a tab: B's panel empties and folds, its sibling takes its place.
    ek_ui_dock_place(d, wb, (u32)ek_ui_dock_leaf_of(d, wa), EK_UI_DOCK_CENTER, 0, 0, true);
    CHECK(ek_ui_dock_leaf_of(d, wb) == ek_ui_dock_leaf_of(d, wa) && d->dock[ek_ui_dock_leaf_of(d, wa)].tabs[0] == wb);
    u32 leaves = 0;
    for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) leaves += d->dock[i].space && !d->dock[i].split;
    CHECK(leaves == 2); // A+B, and C
    // A hidden tab to the front by its title.
    CHECK(d->dock[ek_ui_dock_leaf_of(d, wa)].active == wb && ek_ui_window_show(d, sp_str_lit("A")));
    CHECK(d->dock[ek_ui_dock_leaf_of(d, wa)].active == wa && d->dock_focus == wa && !ek_ui_window_show(d, sp_str_lit("Z")));
  }

  // Tab in text: a one-line field hands the keyboard to the next field; a text area indents (Shift+Tab: out).
  {
    c8 fa[16] = "a", fb[16] = "b", area[64] = "x";
    bool b_focused = false;
    for (u32 f = 0; f < 10; f++) {
      ui_step(&r, f == 4 ? EK_UI_NAV_NEXT : 0u, f == 4 ? EK_UI_KEY_TAB : 0u);
      r.in.mouse = (ek_vec2_t){ 40, 10 };
      r.in.mouse_pressed[0] = r.in.mouse_down[0] = f == 1;
      r.in.mouse_released[0] = f == 2;
      if (f == 7) r.in.text = sp_str_lit("!");
      ek_ui_frame_begin(ui, &r.in);
      ek_ui_text_field(ui, sp_str_lit("A##fa"), fa, sizeof(fa));
      ek_ui_signal_t sb = ek_ui_text_field(ui, sp_str_lit("B##fb"), fb, sizeof(fb));
      ek_ui_frame_end(ui);
      if (f == 6) b_focused = sb.focused;
    }
    CHECK(b_focused && sp_str_equal(sp_cstr_as_str(fb), sp_str_lit("b!")) && sp_str_equal(sp_cstr_as_str(fa), sp_str_lit("a")));
    for (u32 f = 0; f < 8; f++) {
      ui_step(&r, f == 4 || f == 6 ? EK_UI_NAV_NEXT : 0u, f == 4 || f == 6 ? EK_UI_KEY_TAB : 0u);
      r.in.mods = f == 6 ? EK_MOD_SHIFT : 0u;
      r.in.mouse = (ek_vec2_t){ 40, 20 };
      r.in.mouse_pressed[0] = r.in.mouse_down[0] = f == 1;
      r.in.mouse_released[0] = f == 2;
      if (f == 3) r.in.keys = EK_UI_KEY_HOME;
      ek_ui_frame_begin(ui, &r.in);
      ek_ui_text_area(ui, sp_str_lit("##area"), area, sizeof(area), 100);
      ek_ui_frame_end(ui);
      if (f == 4) CHECK(sp_str_equal(sp_cstr_as_str(area), sp_str_lit("    x")));
      if (f == 6) CHECK(sp_str_equal(sp_cstr_as_str(area), sp_str_lit("x")));
    }
    r.in.mods = 0;
  }

  // The windows' arrangement round-trips through text; junk is refused and changes nothing.
  {
    ek_temp_t tmp = ek_scratch_begin(NULL);
    sp_str_t saved = ek_ui_windows_save(ui, tmp.arena);
    CHECK(saved.len > 20 && ek_ui_windows_load(ui, saved));
    sp_str_t again = ek_ui_windows_save(ui, tmp.arena);
    CHECK(sp_str_equal(saved, again));
    CHECK(!ek_ui_windows_load(ui, sp_str_lit("ek_ui_windows 1\nnode 999 1 0 0 0 0 0.5 0 0\n")));
    CHECK(!ek_ui_windows_load(ui, sp_str_lit("hello")));
    CHECK(sp_str_equal(ek_ui_windows_save(ui, tmp.arena), saved));
    ek_temp_end(tmp);
  }

  // A text area: Enter makes lines; typing coalesces into one undo step, a pause starts another; undo and redo.
  c8 text[64] = "";
  for (u32 f = 0; f < 80; f++) {
    ui_step(&r, 0, 0);
    r.in.mouse = (ek_vec2_t){ 40, 30 };
    r.in.mouse_pressed[0] = r.in.mouse_down[0] = f == 1;
    r.in.mouse_released[0] = f == 2;
    if (f == 3) r.in.text = sp_str_lit("ab");
    if (f == 4) r.in.keys = EK_UI_KEY_ENTER;
    if (f == 5) r.in.text = sp_str_lit("cd");
    if (f == 70) r.in.text = sp_str_lit("e"); // a second later
    if (f == 72) r.in.keys = EK_UI_KEY_UNDO;
    if (f == 74) r.in.keys = EK_UI_KEY_UNDO;
    if (f == 76) r.in.keys = EK_UI_KEY_REDO;
    ek_ui_frame_begin(ui, &r.in);
    ek_ui_text_area(ui, sp_str_lit("notes"), text, sizeof(text), 120);
    ek_ui_frame_end(ui);
    sp_str_t now = sp_cstr_as_str(text);
    if (f == 5) CHECK(sp_str_equal(now, sp_str_lit("ab\ncd")));
    if (f == 70) CHECK(sp_str_equal(now, sp_str_lit("ab\ncde")));
    if (f == 72) CHECK(sp_str_equal(now, sp_str_lit("ab\ncd")));
    if (f == 74) CHECK(now.len == 0);
    if (f == 76) CHECK(sp_str_equal(now, sp_str_lit("ab\ncd")));
  }

  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// Red-team regression checks: malformed inputs and edge cases across parsers and base.
static void test_redteam_regressions(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_arena_t *scratch = ek_arena_create(EK_MB(64));

  // 1. SVG hex colour with >8 hex digits must fail cleanly (no stack overflow).
  ek_color_t col = {0};
  CHECK(!ek_svg_color(sp_str_lit("#112233445566778899"), &col));
  CHECK(!ek_svg_color(sp_str_lit("#12345"), &col));
  CHECK(ek_svg_color(sp_str_lit("#11223344"), &col) && col.r == 0x11 && col.a == 0x44);

  // 2. DEFLATE of 512 KB of incompressible data at level 6 (stored blocks every ~16K symbols).
  u64 rlen = 512u * 1024u;
  u8 *rnd = ek_arena_push_no_zero(arena, rlen, 16);
  ek_rng_t rng = ek_rng_seed(0xC0FFEE1234ull, 1);
  for (u64 i = 0; i < rlen; i++) rnd[i] = (u8)ek_rng_u32(&rng);
  sp_mem_slice_t comp = ek_deflate(arena, scratch, (sp_mem_slice_t){ rnd, rlen }, EK_DEFLATE_ZLIB, 6);
  CHECK(comp.len > 0);
  sp_mem_slice_t back = {0};
  CHECK(ek_inflate(arena, comp, EK_DEFLATE_ZLIB, rlen + 64u, &back) == EK_OK);
  CHECK(back.len == rlen && sp_mem_is_equal(back.data, rnd, rlen));

  // 3. Radiance HDR: missing trailing newline, CRLF headers, and width overflow.
  ek_image_hdr_t hdr = {0};
  const char *no_nl = "#?RADIANCE\n\n-Y 2 +X 2";
  CHECK(ek_image_decode_hdr(arena, (sp_mem_slice_t){ (u8 *)no_nl, sp_cstr_len(no_nl) }, &hdr) != EK_OK);
  const char *huge_w = "#?RADIANCE\n\n-Y 9999999999 +X 2\n\0\0\0\0";
  CHECK(ek_image_decode_hdr(arena, (sp_mem_slice_t){ (u8 *)huge_w, sp_cstr_len(huge_w) }, &hdr) != EK_OK);
  u8 crlf_hdr[] = "#?RADIANCE\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n-Y 1 +X 1\r\n\x80\x80\x80\x80";
  CHECK(ek_image_decode_hdr(arena, (sp_mem_slice_t){ crlf_hdr, sizeof(crlf_hdr) - 1u }, &hdr) == EK_OK &&
        hdr.width == 1 && hdr.height == 1);

  // 4. Empty shape morph copy (no NULL memcpy UB) and ek_tween_arc at 360 degrees.
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_shape_t empty = {0}, sq = ek_shape_make(arena, 16);
  ek_shape_rect(&sq, (ek_rect_t){ 0, 0, 10, 10 }, 0.0f);
  ek_morph_t em = ek_morph_make(arena, &empty, &sq, 8);
  CHECK(em.pairs == 1);
  ek_vec2_t a360 = ek_tween_arc((ek_vec2_t){ 0, 0 }, (ek_vec2_t){ 10, 0 }, 0.5f, 360.0f);
  CHECK(a360.x == 5.0f && a360.y == 0.0f);

  // 5. Short PS4 HID report (must not read past end) and WAV encode overflow guard.
  ek_pads_t pads = {0};
  ek_event_queue_t q = {0};
  ek_pad_info_t pinfo = { .kind = EK_PAD_KIND_PS4 };
  ek_ps_t ps = { .kind = EK_PAD_KIND_PS4, .slot = ek_pads_attach(&pads, &q, 0x505334ull, &pinfo) };
  u8 short_bt[10] = { 0x11, 0x80, 0x00, 128, 128, 128, 128, 0x08, 0x00, 0x00 };
  ek_ps_input(&ps, &pads, &q, short_bt, sizeof(short_bt)); // 7 bytes of state: below triggers+2 (9), must not OOB
  sp_mem_slice_t bad_wav = ek_wav_encode(arena, NULL, UINT64_MAX / 2u, 2, 48000);
  CHECK(bad_wav.len == 0);

  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);
}

#if defined(EK_VIDEO_H264)
typedef struct {
  u8 *buf;
  u64 len, cap;
} test_mp4_buf_t;

static bool test_mp4_write(void *user, const void *data, u64 len) {
  test_mp4_buf_t *b = user;
  if (b->len + len > b->cap) return false;
  EK_MEM_COPY(b->buf + b->len, data, len);
  b->len += len;
  return true;
}

static u32 test_be32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static bool test_mp4_find_tag(const u8 *buf, u64 len, const char *tag) {
  for (u64 i = 0; i + 4u <= len; i++) {
    if (EK_MEM_EQ(buf + i, tag, 4)) return true;
  }
  return false;
}
#endif

// Video service: BT.709 RGBA->I420, AAC-LC encoder, H.264 (including 1080p),
// faststart MP4 & MOV container boxes, determinism.
static void test_video(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(128));

  // 1. Colour conversion: black, white, BT.709 red/green, and strided vs packed parity.
  u8 rgba_blk[16] = { 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 };
  u8 rgba_wht[16] = { 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 };
  u8 rgba_red[16] = { 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255 };
  u8 y4[4], u1[1], v1[1];
  ek_video_rgba_to_i420(rgba_blk, 0, 2, 2, y4, u1, v1, 0, 2);
  CHECK(y4[0] == 16 && u1[0] == 128 && v1[0] == 128);
  ek_video_rgba_to_i420(rgba_wht, 0, 2, 2, y4, u1, v1, 0, 2);
  CHECK(y4[0] == 235 && u1[0] == 128 && v1[0] == 128);
  ek_video_rgba_to_i420(rgba_red, 0, 2, 2, y4, u1, v1, 0, 2);
  CHECK(y4[0] >= 62 && y4[0] <= 64 && u1[0] >= 101 && u1[0] <= 103 && v1[0] == 240);

  // Strided conversion matches packed conversion on a 16x16 crop from a 24x16 image.
  u8 wide_img[24 * 16 * 4], pack_img[16 * 16 * 4];
  for (u32 r = 0; r < 16; r++) {
    for (u32 c = 0; c < 24; c++) {
      u8 *p = wide_img + (r * 24u + c) * 4u;
      p[0] = (u8)(c * 10u), p[1] = (u8)(r * 15u), p[2] = (u8)((c + r) * 5u), p[3] = 255;
    }
    EK_MEM_COPY(pack_img + r * 16u * 4u, wide_img + r * 24u * 4u, 16u * 4u);
  }
  u8 ya[256], ua[64], va[64], yb[256], ub[64], vb[64];
  ek_video_rgba_to_i420(wide_img, 24u * 4u, 16, 16, ya, ua, va, 0, 16);
  ek_video_rgba_to_i420(pack_img, 0, 16, 16, yb, ub, vb, 0, 16);
  CHECK(EK_MEM_EQ(ya, yb, 256) && EK_MEM_EQ(ua, ub, 64) && EK_MEM_EQ(va, vb, 64));

  // 2. AAC-LC encoder: config bytes, fast MDCT vs direct O(N^2) MDCT, determinism, bitrate bounds.
  ek_aac_t *aac1 = ek_aac_create(arena, &(ek_aac_desc_t){ .sample_rate = 48000, .channels = 2, .bitrate = 192000 });
  ek_aac_t *aac2 = ek_aac_create(arena, &(ek_aac_desc_t){ .sample_rate = 48000, .channels = 2, .bitrate = 192000 });
  ek_aac_t *aac_m = ek_aac_create(arena, &(ek_aac_desc_t){ .sample_rate = 48000, .channels = 1 });
  CHECK(aac1 && aac2 && aac_m);
  u8 asc[8] = {0};
  CHECK(ek_aac_config(aac1, asc) == 2 && asc[0] == 0x11 && asc[1] == 0x90);
  CHECK(ek_aac_config(aac_m, asc) == 2 && asc[0] == 0x11 && asc[1] == 0x88);

  // Verify fast 512-FFT MDCT against direct cosine formula on a deterministic signal.
  f32 mx[EK_AAC_N], fast_out[EK_AAC_M];
  for (u32 n = 0; n < EK_AAC_N; n++) mx[n] = ek_sinf((f32)n * 0.05f) * 10000.0f + ek_cosf((f32)n * 0.23f) * 4000.0f;
  ek_aac_mdct(aac1, mx, fast_out);
  f32 max_err = 0.0f, max_mag = 1.0f;
  for (u32 k = 0; k < EK_AAC_M; k += 37u) {
    f64 direct = 0.0;
    for (u32 n = 0; n < EK_AAC_N; n++) {
      f64 w = (f64)aac1->win[n];
      // Exact cycle reduction mod 2*N before ek_cosf so f32 angle stays in [0, 2*pi).
      f64 cycles = ((f64)n + 512.5) * ((f64)k + 0.5) / (f64)EK_AAC_N;
      cycles -= (f64)(s64)cycles;
      direct += (f64)mx[n] * w * (f64)ek_cosf((f32)(2.0 * (f64)EK_PI * cycles));
    }
    f32 ref = (f32)(2.0 * direct);
    f32 err = ek_absf(fast_out[k] - ref);
    if (err > max_err) max_err = err;
    if (ek_absf(ref) > max_mag) max_mag = ek_absf(ref);
  }
  CHECK(max_err / max_mag < 1e-4f);

  s16 pcm[EK_AAC_FRAME_SAMPLES * 2u];
  for (u32 f = 0; f < 6; f++) {
    for (u32 i = 0; i < EK_AAC_FRAME_SAMPLES; i++) {
      f32 t = (f32)(f * EK_AAC_FRAME_SAMPLES + i) / 48000.0f;
      pcm[i * 2u] = (s16)(ek_sinf(t * 2.0f * EK_PI * 440.0f) * 18000.0f);
      pcm[i * 2u + 1u] = (s16)(ek_sinf(t * 2.0f * EK_PI * 880.0f) * 14000.0f);
    }
    sp_mem_slice_t o1 = {0}, o2 = {0};
    CHECK(ek_aac_encode(aac1, pcm, &o1) && ek_aac_encode(aac2, pcm, &o2));
    CHECK(o1.len > 0 && o1.len <= 1536u && o1.len == o2.len && EK_MEM_EQ(o1.data, o2.data, o1.len));
  }

  // 3. H.264 encoder (including non-multiple-of-16 sizes like 320x180 and 1920x1080) & MP4/MOV faststart muxing.
#if defined(EK_VIDEO_H264)
  CHECK(ek_h264_create(arena, &(ek_h264_desc_t){ .width = 127, .height = 128 }) == NULL); // odd rejected
  ek_h264_t *hd = ek_h264_create(arena, &(ek_h264_desc_t){ .width = 1920, .height = 1080, .quality = 70, .fps = 60.0f });
  CHECK(hd != NULL); // 1080 is not a multiple of 16: const_input_flag=1 must support it
  // Non-multiple-of-16 width AND height (e.g. tiled WM 324x182): repacked stride must encode cleanly.
  {
    ek_h264_t *tiled = ek_h264_create(arena, &(ek_h264_desc_t){ .width = 324, .height = 182, .quality = 70, .fps = 30.0f });
    CHECK(tiled != NULL);
    u8 *ty = ek_arena_push(arena, 324u * 182u, 64);
    u8 *tu = ek_arena_push(arena, 162u * 91u, 64);
    u8 *tv = ek_arena_push(arena, 162u * 91u, 64);
    sp_mem_slice_t tc = {0};
    bool tkey = false;
    CHECK(tiled && ek_h264_encode(tiled, ty, tu, tv, &tc, &tkey) && tc.len > 0 && tkey);
  }

  u32 w = 320, h = 180; // non-multiple-of-16 height too
  ek_h264_t *enc = ek_h264_create(arena, &(ek_h264_desc_t){ .width = w, .height = h, .quality = 75, .fps = 30.0f });
  CHECK(enc != NULL);
  u8 *rgba = ek_arena_push(arena, (u64)w * h * 4u, 16);
  u8 *py = ek_arena_push(arena, (u64)w * h, 64);
  u8 *pu = ek_arena_push(arena, (u64)(w / 2u) * (h / 2u), 64);
  u8 *pv = ek_arena_push(arena, (u64)(w / 2u) * (h / 2u), 64);

  ek_mp4_t *mp4 = ek_mp4_create(&(ek_mp4_desc_t){
    .quicktime = false, .width = w, .height = h, .audio_rate = 48000, .audio_channels = 2,
    .audio_codec = EK_MP4_AUDIO_AAC, .aac_config = { 0x11, 0x90 }, .aac_config_len = 2, .aac_delay = EK_AAC_FRAME_SAMPLES,
  });
  ek_mp4_t *mov = ek_mp4_create(&(ek_mp4_desc_t){
    .quicktime = true, .width = w, .height = h, .audio_rate = 48000, .audio_channels = 2, .audio_codec = EK_MP4_AUDIO_PCM,
  });
  CHECK(mp4 && mov);
  // Empty container must fail finish cleanly.
  test_mp4_buf_t empty_buf = { ek_arena_push(arena, 1024, 16), 0, 1024 };
  CHECK(!ek_mp4_finish(mp4, test_mp4_write, &empty_buf));

  for (u32 f = 0; f < 4; f++) {
    for (u32 r = 0; r < h; r++) {
      for (u32 c = 0; c < w; c++) {
        u8 *px = rgba + ((u64)r * w + c) * 4u;
        px[0] = (u8)((c + f * 8u) & 255u), px[1] = (u8)((r + f * 4u) & 255u), px[2] = (u8)(f * 30u), px[3] = 255u;
      }
    }
    ek_video_rgba_to_i420(rgba, 0, w, h, py, pu, pv, 0, h);
    sp_mem_slice_t coded = {0};
    bool key = false;
    CHECK(ek_h264_encode(enc, py, pu, pv, &coded, &key));
    if (f == 0) CHECK(key);
    else CHECK(!key);
    CHECK(ek_mp4_video(mp4, coded, 1.0 / 30.0, key));
    CHECK(ek_mp4_video(mov, coded, 1.0 / 30.0, key));
    sp_mem_slice_t af = {0};
    CHECK(ek_aac_encode(aac1, pcm, &af));
    CHECK(ek_mp4_audio_aac(mp4, af, EK_AAC_FRAME_SAMPLES));
    CHECK(ek_mp4_audio(mov, pcm, EK_AAC_FRAME_SAMPLES));
  }

  test_mp4_buf_t mbuf = { ek_arena_push(arena, EK_MB(4), 16), 0, EK_MB(4) };
  test_mp4_buf_t qbuf = { ek_arena_push(arena, EK_MB(4), 16), 0, EK_MB(4) };
  CHECK(ek_mp4_finish(mp4, test_mp4_write, &mbuf));
  CHECK(ek_mp4_finish(mov, test_mp4_write, &qbuf));

  // Verify top-level faststart box layout: ftyp -> moov -> mdat, exact file length.
  u32 s0 = test_be32(mbuf.buf), s1 = test_be32(mbuf.buf + s0), s2 = test_be32(mbuf.buf + s0 + s1);
  CHECK(EK_MEM_EQ(mbuf.buf + 4, "ftyp", 4) && EK_MEM_EQ(mbuf.buf + s0 + 4, "moov", 4) &&
        EK_MEM_EQ(mbuf.buf + s0 + s1 + 4, "mdat", 4) && (u64)s0 + s1 + s2 == mbuf.len);
  CHECK(test_mp4_find_tag(mbuf.buf + s0, s1, "avcC") && test_mp4_find_tag(mbuf.buf + s0, s1, "nclx") &&
        test_mp4_find_tag(mbuf.buf + s0, s1, "mp4a") && test_mp4_find_tag(mbuf.buf + s0, s1, "esds") &&
        test_mp4_find_tag(mbuf.buf + s0, s1, "elst"));

  u32 qs0 = test_be32(qbuf.buf), qs1 = test_be32(qbuf.buf + qs0), qs2 = test_be32(qbuf.buf + qs0 + qs1);
  CHECK(EK_MEM_EQ(qbuf.buf + 4, "ftyp", 4) && EK_MEM_EQ(qbuf.buf + qs0 + 4, "moov", 4) &&
        EK_MEM_EQ(qbuf.buf + qs0 + qs1 + 4, "mdat", 4) && (u64)qs0 + qs1 + qs2 == qbuf.len);
  CHECK(test_mp4_find_tag(qbuf.buf + qs0, qs1, "avcC") && test_mp4_find_tag(qbuf.buf + qs0, qs1, "nclc") &&
        test_mp4_find_tag(qbuf.buf + qs0, qs1, "sowt"));

  ek_mp4_destroy(mp4);
  ek_mp4_destroy(mov);
#endif

  // 4. BGRA -> I420 parity vs RGBA -> I420, and BT.601 I420 -> RGBA8 conversion + row split parity.
  {
    u8 bgra_img[16 * 16 * 4];
    for (u32 i = 0; i < 16u * 16u; i++) {
      bgra_img[i * 4u + 0u] = pack_img[i * 4u + 2u];
      bgra_img[i * 4u + 1u] = pack_img[i * 4u + 1u];
      bgra_img[i * 4u + 2u] = pack_img[i * 4u + 0u];
      bgra_img[i * 4u + 3u] = pack_img[i * 4u + 3u];
    }
    u8 ybg[256], ubg[64], vbg[64];
    ek_video_bgra_to_i420(bgra_img, 0, 16, 16, ybg, ubg, vbg, 0, 16);
    CHECK(EK_MEM_EQ(ybg, yb, 256) && EK_MEM_EQ(ubg, ub, 64) && EK_MEM_EQ(vbg, vb, 64));

    // BT.601 I420 -> RGBA8: black (Y=16,Cb=128,Cr=128) and white (Y=235,Cb=128,Cr=128), plus split rows.
    u8 y_blk[4] = { 16, 16, 16, 16 }, y_wht[4] = { 235, 235, 235, 235 }, c_mid[1] = { 128 };
    u8 out_px[16] = {0};
    ek_video_i420_to_rgba(y_blk, 2, c_mid, 1, c_mid, 1, 2, 2, out_px, 0, 2);
    CHECK(out_px[0] == 0 && out_px[1] == 0 && out_px[2] == 0 && out_px[3] == 255);
    ek_video_i420_to_rgba(y_wht, 2, c_mid, 1, c_mid, 1, 2, 2, out_px, 0, 2);
    CHECK(out_px[0] == 255 && out_px[1] == 255 && out_px[2] == 255 && out_px[3] == 255);

    u8 full_rgba[16 * 16 * 4], split_rgba[16 * 16 * 4];
    ek_video_i420_to_rgba(yb, 16, ub, 8, vb, 8, 16, 16, full_rgba, 0, 16);
    ek_video_i420_to_rgba(yb, 16, ub, 8, vb, 8, 16, 16, split_rgba, 0, 6);
    ek_video_i420_to_rgba(yb, 16, ub, 8, vb, 8, 16, 16, split_rgba, 6, 16);
    CHECK(EK_MEM_EQ(full_rgba, split_rgba, sizeof(full_rgba)));
  }

  // 5. MPEG-1 + MP2 playback decoder (pl_mpeg adapter): corrupt rejection + full decode/seek/rewind on demo.mpg.
  {
    u8 junk[64] = { 0x12, 0x34, 0x56, 0x78 };
    CHECK(ek_mpeg1_open((sp_mem_slice_t){ NULL, 0 }) == NULL);
    CHECK(ek_mpeg1_open((sp_mem_slice_t){ junk, sizeof(junk) }) == NULL);

    sp_mem_slice_t mpg = {0};
    if (ek_platform_file_read(NULL, arena, sp_str_lit("samples/24_video/data/demo.mpg"), &mpg) == EK_OK) {
      ek_mpeg1_t *dec = ek_mpeg1_open(mpg);
      CHECK(dec != NULL);
      if (dec) {
        ek_mpeg1_info_t mi = ek_mpeg1_info(dec);
        CHECK(mi.has_video && mi.width == 640 && mi.height == 360 && mi.fps >= 29.0 && mi.duration >= 5.0);
        CHECK(mi.has_audio && mi.audio_rate == 48000);

        ek_mpeg1_frame_t f0 = {0}, f1 = {0};
        CHECK(ek_mpeg1_decode_video(dec, &f0) && f0.width == 640 && f0.height == 360 && f0.y != NULL);
        CHECK(ek_mpeg1_decode_video(dec, &f1) && f1.pts > f0.pts);

        // Convert a decoded frame to RGBA8 and verify non-blank content.
        u8 *rgba_frame = ek_arena_push(arena, (u64)f0.width * f0.height * 4u, 16);
        ek_video_i420_to_rgba(f0.y, f0.y_stride, f0.cb, f0.cb_stride, f0.cr, f0.cr_stride, f0.width, f0.height, rgba_frame, 0, f0.height);
        u64 non_zero = 0;
        for (u64 i = 0; i < (u64)f0.width * f0.height; i++) {
          if (rgba_frame[i * 4u] | rgba_frame[i * 4u + 1u] | rgba_frame[i * 4u + 2u]) non_zero++;
        }
        CHECK(non_zero > 10000u);

        // Decode MP2 audio frames and confirm non-silent samples.
        f32 max_abs = 0.0f;
        for (u32 k = 0; k < 20u; k++) {
          ek_mpeg1_audio_t au = {0};
          if (!ek_mpeg1_decode_audio(dec, &au)) break;
          CHECK(au.count == EK_MPEG1_AUDIO_SAMPLES && au.interleaved != NULL);
          for (u32 i = 0; i < au.count * 2u; i++) {
            f32 a = ek_absf(au.interleaved[i]);
            if (a > max_abs) max_abs = a;
          }
        }
        CHECK(max_abs > 0.05f);

        // Seek forward, repeated same-time seeks (exercises pl_mpeg patch 0001), end seek, and rewind.
        CHECK(ek_mpeg1_seek(dec, 2.0, true));
        CHECK(ek_mpeg1_seek(dec, 2.0, true));
        CHECK(ek_mpeg1_seek(dec, 0.05, true));
        CHECK(ek_mpeg1_seek(dec, 0.05, true));
        CHECK(ek_mpeg1_seek(dec, 5.9, true));
        CHECK(ek_mpeg1_seek(dec, 2.0, true));
        ek_mpeg1_frame_t fs = {0};
        CHECK(ek_mpeg1_decode_video(dec, &fs) && fs.pts >= 1.8);
        ek_mpeg1_rewind(dec);
        ek_mpeg1_frame_t fr = {0};
        CHECK(ek_mpeg1_decode_video(dec, &fr) && fr.pts < 0.2);

        // Decode all the way to EOF, rewind, and decode a second pass (exercises full loop lifecycle).
        u32 total_v = 1u;
        while (ek_mpeg1_decode_video(dec, &fr)) total_v++;
        CHECK(total_v >= 170u && total_v <= 190u);
        ek_mpeg1_rewind(dec);
        u32 second_v = 0u;
        while (second_v < 10u && ek_mpeg1_decode_video(dec, &fr)) second_v++;
        CHECK(second_v == 10u && fr.pts < 1.0);
        ek_mpeg1_destroy(dec);
      }
    }
  }
  ek_arena_destroy(arena);
}

// Bridge callbacks for testing ek/text/latex/ with real Latin Modern Math OpenType MATH data.
typedef struct { ek_text_t *text; ek_font_h font; } test_math_bridge_t;
static u32 test_mb_glyph(void *u, u32 cp) { test_math_bridge_t *b = u; return ek_text_glyph_index(b->text, b->font, cp); }
static bool test_mb_metrics(void *u, u32 g, ek_latex_font_metrics_t *o) {
  test_math_bridge_t *b = u; ek_glyph_metrics_t m;
  if (!ek_text_glyph_metrics(b->text, b->font, g, &m)) return false;
  *o = (ek_latex_font_metrics_t){ m.advance, m.x0, m.y0, m.x1, m.y1 }; return true;
}
static f32 test_mb_italic(void *u, u32 g) { test_math_bridge_t *b = u; return ek_text_math_italic_corr(b->text, b->font, g); }
static bool test_mb_accent(void *u, u32 g, f32 *x) { test_math_bridge_t *b = u; return ek_text_math_accent_x(b->text, b->font, g, x); }
static u32 test_mb_variants(void *u, u32 g, bool v, ek_latex_font_variant_t *o, u32 c) {
  test_math_bridge_t *b = u; ek_latex_variant_t tmp[EK_LATEX_MAX_VARIANTS];
  u32 n = ek_text_math_variants(b->text, b->font, g, v, tmp, EK_MIN(c, (u32)EK_LATEX_MAX_VARIANTS));
  for (u32 i = 0; i < n && i < c; i++) o[i] = (ek_latex_font_variant_t){ tmp[i].glyph, tmp[i].advance };
  return n;
}
static bool test_mb_assembly(void *u, u32 g, bool v, ek_latex_font_assembly_t *o) {
  test_math_bridge_t *b = u; ek_latex_assembly_t a;
  if (!ek_text_math_assembly(b->text, b->font, g, v, &a)) return false;
  o->italics_correction = a.italics_correction;
  o->part_count = EK_MIN(a.part_count, (u32)EK_LATEX_TS_MAX_PARTS);
  for (u32 i = 0; i < o->part_count; i++) {
    o->parts[i] = (ek_latex_font_part_t){ a.parts[i].glyph, a.parts[i].start_connector, a.parts[i].end_connector,
                                         a.parts[i].full_advance, a.parts[i].extender };
  }
  return true;
}

typedef struct { ek_vec3_t a, b; } morph_edge_t;

static bool morph_same(ek_vec3_t a, ek_vec3_t b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// A morph at many moments: a closed surface (every edge of a triangle is there once the other way round), finite,
// in the boxes' reach, normals of length one; at the ends the meshes themselves.
static void test_mesh_morph(u32 *failures, ek_arena_t *arena, const ek_mesh_data_t *from, const ek_mesh_data_t *to, const char *name) {
  ek_temp_t temp = ek_temp_begin(arena);
  ek_mesh_morph_t m = ek_mesh_morph_make(arena, from, to);
  CHECK(m.vertex_count && m.vertex_count == m.tri_count * 3u && m.vertex_count < 200000u);
  ek_vec3_t *pos = EK_PUSH_ARRAY(arena, ek_vec3_t, m.vertex_count), *norm = EK_PUSH_ARRAY(arena, ek_vec3_t, m.vertex_count);
  u32 slots = 1;
  while (slots < m.vertex_count * 2u) slots *= 2u;
  morph_edge_t *table = EK_PUSH_ARRAY(arena, morph_edge_t, slots);
  s32 *seen = EK_PUSH_ARRAY(arena, s32, slots);
  bool *used = EK_PUSH_ARRAY(arena, bool, slots);
  ek_aabb_t reach = { ek_vec3_min(m.box_a.min, m.box_b.min), ek_vec3_max(m.box_a.max, m.box_b.max) };
  u32 open = 0, bad = 0, most = 0;
  for (u32 step = 1; step < 20u; step++) {
    f32 t = (f32)step / 20.0f;
    ek_mesh_data_t d = ek_mesh_morph_eval(&m, t, pos, norm);
    CHECK(d.vertex_count == m.vertex_count && ek_mesh_data_check(&d));
    EK_MEM_ZERO(seen, (u64)slots * sizeof(s32));
    EK_MEM_ZERO(used, slots);
    u32 tris = 0;
    for (u32 i = 0; i < m.vertex_count; i += 3u) {
      bool flat = morph_same(pos[i], pos[i + 1u]) && morph_same(pos[i], pos[i + 2u]); // the filler at the end
      tris += !flat;
      for (u32 k = 0; k < 3u; k++) {
        ek_vec3_t p = pos[i + k], n = norm[i + k], q = pos[i + (k + 1u) % 3u];
        f32 slack = 0.1f * ek_vec3_length_sq(ek_vec3_sub(reach.max, reach.min));
        bad += !(p.x >= reach.min.x - slack && p.x <= reach.max.x + slack && p.y >= reach.min.y - slack && p.y <= reach.max.y + slack &&
                 p.z >= reach.min.z - slack && p.z <= reach.max.z + slack);
        bad += ek_absf(ek_vec3_length_sq(n) - 1.0f) > 1e-3f;
        if (flat || morph_same(p, q)) continue;
        // Counted up one way, down the other: closed is all zeros.
        bool swap = p.x > q.x || (p.x == q.x && (p.y > q.y || (p.y == q.y && p.z > q.z)));
        morph_edge_t e = swap ? (morph_edge_t){ q, p } : (morph_edge_t){ p, q };
        u32 h = (u32)sp_hash_bytes(&e, sizeof(e), 1) & (slots - 1u);
        while (used[h] && !(morph_same(table[h].a, e.a) && morph_same(table[h].b, e.b))) h = (h + 1u) & (slots - 1u);
        used[h] = true;
        table[h] = e;
        seen[h] += swap ? -1 : 1;
      }
    }
    for (u32 i = 0; i < slots; i++) open += used[i] && seen[i] != 0;
    most = EK_MAX(most, tris);
    CHECK(tris > 100u);
  }
  if (open || bad) EK_LOG(EK_LOG_ERROR, "test", "mesh morph {}: {} open edges, {} bad vertices", sp_fmt_cstr(name), sp_fmt_uint(open), sp_fmt_uint(bad));
  CHECK(open == 0 && bad == 0);
  CHECK(most * 3u <= m.vertex_count);
  for (u32 end = 0; end < 2u; end++) {
    const ek_mesh_data_t *mesh = end ? to : from;
    ek_mesh_morph_eval(&m, end ? 1.0f : 0.0f, pos, norm);
    u32 n = mesh->indices ? mesh->index_count : mesh->vertex_count, wrong = 0;
    for (u32 i = 0; i < n; i++) wrong += !morph_same(pos[i], mesh->positions[mesh->indices ? mesh->indices[i] : i]);
    CHECK(wrong == 0);
  }
  ek_temp_end(temp);
}

static void test_math_and_morph(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(128));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));

  // 1. OpenType MATH table on Latin Modern Math + CFF outlines.
  sp_mem_slice_t font_bytes = {0};
  if (ek_platform_file_read(NULL, arena, sp_str_lit("ek/_vendors/fonts/latinmodern-math.otf"), &font_bytes) == EK_OK) {
    ek_text_t *text = ek_text_create(arena);
    ek_font_h mf = ek_text_font_load(text, font_bytes, sp_str_lit("latinmodern-math.otf"));
    CHECK(mf.v != 0);
    ek_latex_constants_t mc = {0};
    CHECK(ek_text_math_constants(text, mf, &mc) && mc.present);
    CHECK(mc.axis_height > 0.20f && mc.axis_height < 0.30f);
    CHECK(mc.fraction_rule_thickness > 0.03f && mc.fraction_rule_thickness < 0.06f);
    CHECK(mc.script_scale > 0.65f && mc.script_scale < 0.75f);
    CHECK(mc.script_script_scale > 0.45f && mc.script_script_scale < 0.55f);

    // Stretchy delimiters & integral variants + CFF outlines.
    u32 g_lparen = ek_text_glyph_index(text, mf, '(');
    u32 g_int    = ek_text_glyph_index(text, mf, 0x222Bu);
    u32 g_rad    = ek_text_glyph_index(text, mf, 0x221Au);
    CHECK(g_lparen && g_int && g_rad);
    ek_latex_variant_t vars[16];
    CHECK(ek_text_math_variants(text, mf, g_lparen, true, vars, 16) >= 3u);
    CHECK(ek_text_math_variants(text, mf, g_int, true, vars, 16) >= 1u);
    ek_latex_assembly_t asm_p = {0};
    CHECK(ek_text_math_assembly(text, mf, g_lparen, true, &asm_p) && asm_p.part_count >= 2u);
    ek_glyph_outline_t outl = {0};
    CHECK(ek_text_glyph_outline(text, mf, g_int, arena, &outl) && outl.curve_count > 10u);

    // 2. LaTeX parser & TeX Appendix G layout checks.
    test_math_bridge_t br = { text, mf };
    ek_latex_font_iface_t iface = {
      .user = &br,
      .consts = {
        .script_scale = mc.script_scale, .script_script_scale = mc.script_script_scale,
        .display_operator_min_height = mc.display_operator_min_height, .axis_height = mc.axis_height,
        .accent_base_height = mc.accent_base_height, .subscript_shift_down = mc.subscript_shift_down,
        .subscript_top_max = mc.subscript_top_max, .subscript_baseline_drop_min = mc.subscript_baseline_drop_min,
        .superscript_shift_up = mc.superscript_shift_up, .superscript_shift_up_cramped = mc.superscript_shift_up_cramped,
        .superscript_bottom_min = mc.superscript_bottom_min, .superscript_baseline_drop_max = mc.superscript_baseline_drop_max,
        .sub_superscript_gap_min = mc.sub_superscript_gap_min, .superscript_bottom_max_with_sub = mc.superscript_bottom_max_with_sub,
        .space_after_script = mc.space_after_script, .upper_limit_gap_min = mc.upper_limit_gap_min,
        .upper_limit_baseline_rise_min = mc.upper_limit_baseline_rise_min, .lower_limit_gap_min = mc.lower_limit_gap_min,
        .lower_limit_baseline_drop_min = mc.lower_limit_baseline_drop_min, .stack_top_shift_up = mc.stack_top_shift_up,
        .stack_top_display_shift_up = mc.stack_top_display_shift_up, .stack_bottom_shift_down = mc.stack_bottom_shift_down,
        .stack_bottom_display_shift_down = mc.stack_bottom_display_shift_down, .stack_gap_min = mc.stack_gap_min,
        .stack_display_gap_min = mc.stack_display_gap_min, .fraction_num_shift_up = mc.fraction_num_shift_up,
        .fraction_num_display_shift_up = mc.fraction_num_display_shift_up, .fraction_denom_shift_down = mc.fraction_denom_shift_down,
        .fraction_denom_display_shift_down = mc.fraction_denom_display_shift_down, .fraction_num_gap_min = mc.fraction_num_gap_min,
        .fraction_num_display_gap_min = mc.fraction_num_display_gap_min, .fraction_rule_thickness = mc.fraction_rule_thickness,
        .fraction_denom_gap_min = mc.fraction_denom_gap_min, .fraction_denom_display_gap_min = mc.fraction_denom_display_gap_min,
        .overbar_vertical_gap = mc.overbar_vertical_gap, .overbar_rule_thickness = mc.overbar_rule_thickness,
        .overbar_extra_ascender = mc.overbar_extra_ascender, .underbar_vertical_gap = mc.underbar_vertical_gap,
        .underbar_rule_thickness = mc.underbar_rule_thickness, .underbar_extra_descender = mc.underbar_extra_descender,
        .radical_vertical_gap = mc.radical_vertical_gap, .radical_display_vertical_gap = mc.radical_display_vertical_gap,
        .radical_rule_thickness = mc.radical_rule_thickness, .radical_extra_ascender = mc.radical_extra_ascender,
        .radical_kern_before_degree = mc.radical_kern_before_degree, .radical_kern_after_degree = mc.radical_kern_after_degree,
        .radical_degree_bottom_raise = mc.radical_degree_bottom_raise, .min_connector_overlap = mc.min_connector_overlap,
      },
      .glyph_index = test_mb_glyph, .glyph_metrics = test_mb_metrics, .italic_corr = test_mb_italic,
      .accent_x = test_mb_accent, .variants = test_mb_variants, .assembly = test_mb_assembly,
    };

    ek_latex_layout_t frac = ek_latex_typeset(arena, &iface, sp_str_lit("\\frac{a}{b}"), true, EK_WHITE);
    CHECK(!frac.error && frac.glyph_count == 2u && frac.rule_count == 1u);
    CHECK(frac.glyphs[0].y < frac.rules[0].y && frac.glyphs[1].y > frac.rules[0].y); // numerator above bar, denom below

    ek_latex_layout_t rad = ek_latex_typeset(arena, &iface, sp_str_lit("\\sqrt[3]{x^2 + 1}"), true, EK_WHITE);
    CHECK(!rad.error && rad.rule_count == 1u && rad.glyph_count >= 5u);

    ek_latex_layout_t mat = ek_latex_typeset(arena, &iface, sp_str_lit("\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}"), true, EK_WHITE);
    CHECK(!mat.error && mat.glyph_count >= 6u && mat.ascent + mat.descent > 1.8f);

    // Invalid TeX produces a red error layout instead of crashing or empty output.
    ek_latex_layout_t bad = ek_latex_typeset(arena, &iface, sp_str_lit("\\frac{a"), true, EK_WHITE);
    CHECK(bad.error && bad.glyph_count > 0 && bad.glyphs[0].color.r > 200 && bad.glyphs[0].color.g < 120);

    // 3. Formula morph pairing (\ek{key} tags + LCS).
    ek_latex_layout_t ma = ek_latex_typeset(arena, &iface, sp_str_lit("\\ek{a}{a^2} + \\ek{b}{b^2} = \\ek{c}{c^2}"), true, EK_WHITE);
    ek_latex_layout_t mb = ek_latex_typeset(arena, &iface, sp_str_lit("\\ek{c}{c} = \\sqrt{\\ek{a}{a^2} + \\ek{b}{b^2}}"), true, EK_WHITE);
    ek_latex_morph_plan_t plan = ek_latex_morph_match(arena, &ma, &mb);
    CHECK(plan.matched_count >= 6u); // a, 2, +, b, 2, =, c all match across!

    ek_text_destroy(text);
  }

  // 4. 2D <-> 3D polygon triangulation/extrusion (with a hole!), 3D->2D projection, and 3D mesh morphing!
  ek_vec2_t ring_pts[8] = {
    { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 }, // outer square
    { 3, 3 }, { 3, 7 }, { 7, 7 }, { 7, 3 },     // inner hole
  };
  u32 ring_ends[2] = { 4u, 8u };
  ek_mesh_data_t flat_ring = ek_mesh_from_polygons(arena, ring_pts, ring_ends, 2u, 0.1f, 0.0f, true);
  ek_mesh_data_t ext_ring  = ek_mesh_from_polygons(arena, ring_pts, ring_ends, 2u, 0.1f, 0.5f, true);
  CHECK(ek_mesh_data_check(&flat_ring) && flat_ring.vertex_count >= 24u);
  CHECK(ek_mesh_data_check(&ext_ring) && ext_ring.vertex_count > flat_ring.vertex_count);

  // 3D Torus -> 2D silhouette projection & continuous 3D Torus <-> 2D Ring mesh morph!
  ek_mesh_data_t torus = ek_mesh_gen_torus(arena, 1.0f, 0.35f, 16, 10);
  ek_mat4_t proj = ek_mat4_perspective(ek_radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
  ek_mat4_t view = ek_mat4_look_at((ek_vec3_t){ 0, 0, 4 }, (ek_vec3_t){ 0, 0, 0 }, (ek_vec3_t){ 0, 1, 0 });
  ek_mesh_projection_t p2d = ek_mesh_project_2d(arena, &torus, ek_mat4_mul(proj, view), (ek_rect_t){ 0, 0, 1280, 720 });
  CHECK(p2d.loop_count == 1u && p2d.point_count >= 8u);

  ek_mesh_morph_t mm = ek_mesh_morph_make(arena, &torus, &flat_ring);
  CHECK(mm.tri_count > 0 && mm.vertex_count == mm.tri_count * 3u);
  ek_vec3_t *mp = EK_PUSH_ARRAY(arena, ek_vec3_t, mm.vertex_count);
  ek_vec3_t *mn = EK_PUSH_ARRAY(arena, ek_vec3_t, mm.vertex_count);
  ek_mesh_data_t mid = ek_mesh_morph_eval(&mm, 0.5f, mp, mn);
  CHECK(ek_mesh_data_check(&mid));
  ek_mesh_data_t end = ek_mesh_morph_eval(&mm, 1.0f, mp, mn);
  f32 max_z = 0.0f;
  for (u32 i = 0; i < end.vertex_count; i++) max_z = EK_MAX(max_z, ek_absf(end.positions[i].z));
  CHECK(max_z < 1e-4f); // morphed all the way into the flat z = 0 2D shape!
  test_mesh_morph(failures, arena, &torus, &ext_ring, "torus, ring");
  test_mesh_morph(failures, arena, &ext_ring, &torus, "ring, torus");
  test_mesh_morph(failures, arena, &torus, &flat_ring, "torus, flat ring");
  ek_mesh_data_t cube = ek_mesh_gen_cube(arena, 2.0f, 0.5f, 1.0f), ball = ek_mesh_gen_sphere(arena, 0.7f, 12, 20);
  test_mesh_morph(failures, arena, &cube, &ball, "cube, sphere");
  test_mesh_morph(failures, arena, &cube, &cube, "cube, itself");
  // Nothing to make one of: no morph, and evaluating it is safe.
  ek_vec3_t dot[3] = { { 1, 1, 1 }, { 1, 1, 1 }, { 1, 1, 1 } };
  ek_mesh_data_t point = { .positions = dot, .vertex_count = 3 }, empty = {0};
  CHECK(!ek_mesh_morph_make(arena, &point, &point).vertex_count);
  CHECK(!ek_mesh_morph_make(arena, &empty, &cube).vertex_count);
  ek_mesh_morph_t none = {0};
  CHECK(!ek_mesh_morph_eval(&none, 0.5f, mp, mn).vertex_count);

  ek_arena_destroy(arena);
}

// A picture with something everywhere: a gradient, noise, soft alpha, a hole.
static ek_image_t image_test_picture(ek_arena_t *arena, u32 w, u32 h) {
  ek_image_t i = ek_image_noise(arena, w, h, &(ek_noise_pattern_t){ .octaves = 4, .seed = 3 }, 20, EK_COLOR(20, 60, 200, 255), EK_COLOR(255, 220, 90, 255));
  for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) i.rgba[(y * w + x) * 4u + 3u] = (u8)(x * 255u / w);
  ek_image_fill_rect(i, (ek_image_rect_t){ 5, 7, 9, 11 }, (ek_color_t){0}, EK_IMAGE_REPLACE);
  return i;
}

static bool image_same(ek_image_t a, ek_image_t b) {
  return a.width == b.width && a.height == b.height && EK_MEM_EQ(a.rgba, b.rgba, (u64)a.width * a.height * 4u);
}
static u32 image_crc(ek_image_t i) { return ek_crc32(0, i.rgba, (u64)i.width * i.height * 4u); }
static bool color_near(ek_color_t a, ek_color_t b, s32 off) {
  return ek_abs((s32)a.r - b.r) <= off && ek_abs((s32)a.g - b.g) <= off && ek_abs((s32)a.b - b.b) <= off && ek_abs((s32)a.a - b.a) <= off;
}

static void test_color_noise(u32 *failures) {
  for (u32 i = 0; i < 256u; i++) CHECK(ek_srgb_from_linear(ek_srgb_linear[i]) == i);
  f32 worst = 0;
  for (f32 l = 0.0f; l <= 1.0f; l += 0.00037f) {
    f64 exact = l <= 0.0031308f ? (f64)l * 12.92 : 1.055 * __builtin_pow((f64)l, 1.0 / 2.4) - 0.055;
    worst = EK_MAX(worst, ek_absf(ek_srgb_from_linear_f(l) - (f32)(exact * 255.0)));
  }
  CHECK(worst < 0.02f);
  CHECK(ek_srgb_from_linear(-1.0f) == 0 && ek_srgb_from_linear(2.0f) == 255);
  for (u32 i = 0; i < 2000u; i++) {
    ek_color_t c = ek_color_hex(ek_hash_rand(11, i) | 255u);
    ek_vec3_t h = ek_color_to_hsv(c);
    CHECK(color_near(ek_color_hsv(h.x, h.y, h.z, 1.0f), c, 0));
    CHECK(color_near(ek_color_oklab(ek_color_to_oklab(c), 1.0f), c, 1));
    CHECK(color_near(ek_color_from_linear(ek_color_to_linear(c)), c, 0));
    CHECK(ek_color_to_hex(c) == (ek_hash_rand(11, i) | 255u));
  }
  CHECK(color_near(ek_color_hsv(-120, 1, 1, 1), EK_COLOR(0, 0, 255, 255), 0) && color_near(ek_color_hsv(480, 1, 1, 1), EK_COLOR(0, 255, 0, 255), 0));
  ek_vec3_t white = ek_color_to_oklab(EK_WHITE);
  CHECK(ek_absf(white.x - 1.0f) < 1e-3f && ek_absf(white.y) < 1e-3f && ek_absf(white.z) < 1e-3f);
  CHECK(ek_absf(ek_color_contrast(EK_BLACK, EK_WHITE) - 21.0f) < 0.01f);
  CHECK(color_near(ek_color_mix(EK_RED, EK_BLANK, 0.5f), EK_COLOR(230, 41, 55, 128), 1)); // transparent lends no colour
  CHECK(color_near(ek_color_over(EK_WHITE, EK_COLOR(0, 0, 0, 128)), EK_COLOR(187, 187, 187, 255), 1)); // half of the light
  CHECK(color_near(ek_color_lighten(EK_RED, 1), EK_WHITE, 0) && color_near(ek_color_lighten(EK_RED, -1), EK_BLACK, 0));
  for (u32 kind = 0; kind < 4u; kind++) {
    for (u32 ridged = 0; ridged < 2u; ridged++) {
      ek_noise_pattern_t p = { .kind = (ek_noise_kind_t)kind, .seed = 5, .octaves = 3, .period = 4, .ridged = ridged };
      f32 lo = 9, hi = -9, jump = 0;
      for (u32 i = 0; i < 4000u; i++) {
        f32 x = ek_hash_rand_f32(1, i) * 40.0f - 20.0f, y = ek_hash_rand_f32(2, i) * 40.0f - 20.0f, v = ek_noise_2d(&p, x, y);
        lo = EK_MIN(lo, v);
        hi = EK_MAX(hi, v);
        jump = EK_MAX(jump, ek_absf(ek_noise_2d(&p, x + 0.001f, y) - v));
        CHECK(ek_absf(ek_noise_2d(&p, x + 4.0f, y - 8.0f) - v) < 2e-3f); // it tiles
        CHECK(ek_absf(ek_noise_3d(&p, x, y, 4.0f + 0.25f) - ek_noise_3d(&p, x, y, 0.25f)) < 2e-3f);
      }
      CHECK(lo >= -1.01f && hi <= 1.01f && hi - lo > 0.7f && jump < 0.05f);
    }
  }
}

typedef struct { ek_arena_t *arena; u32 crc; } image_lanes_t;
static void image_lanes_body(void *ctx) {
  image_lanes_t *t = ctx;
  if (ek_lane_idx() == 0) {
    const ek_color_t sky[3] = { EK_COLOR(30, 40, 120, 255), EK_COLOR(240, 160, 90, 255), EK_COLOR(20, 20, 30, 255) };
    ek_image_t all[4];
    all[0] = image_test_picture(t->arena, 300, 200);
    all[1] = ek_image_resize(t->arena, all[0], 411, 133, EK_RESIZE_LANCZOS);
    all[2] = ek_image_gradient(t->arena, 200, 200, &(ek_image_gradient_t){ .kind = EK_IMAGE_CONIC, .colors = sky, .count = 3 });
    ek_image_draw_pro(all[2], all[1], &(ek_image_draw_t){ .position = { 100, 100 }, .origin = { 200, 60 }, .scale = { 0.6f, 0.6f }, .rotation = 33, .blend = EK_IMAGE_SCREEN });
    all[3] = ek_image_copy(t->arena, all[2], (ek_image_rect_t){0}, EK_BLANK);
    ek_image_adjust(all[3], &(ek_image_adjust_t){ .exposure = 0.4f, .contrast = 0.3f, .saturation = 0.4f, .hue = 40, .temperature = 0.2f, .gamma = 1.2f, .black = 0.05f });
    for (u32 k = 0; k < 4u; k++) t->crc = t->crc * 31u + image_crc(all[k]);
  }
  ek_lane_sync();
}

// QOI test pictures: noise, gradients, flat blocks, small steps, wandering
// colours, and scattered alpha.
static void qoi_test_image(ek_rng_t *rng, u32 kind, u32 w, u32 h, u32 ch, u8 *px) {
  for (u64 i = 0; i < (u64)w * h; i++) {
    u32 x = (u32)(i % w), y = (u32)(i / w);
    for (u32 c = 0; c < ch; c++) {
      s32 v;
      switch (kind) {
        case 0: v = (s32)(ek_rng_u32(rng) & 255u); break;
        case 1: v = (s32)((x * (c + 1u) + y * 3u) & 255u); break;
        case 2: v = ((x / 7u + y / 5u) & 1u) ? 200 : 30; break;
        case 3: v = (s32)((x + y + c * 40u + ek_rng_below(rng, 5)) & 255u); break;
        case 4: v = i && ek_rng_below(rng, 3) ? px[(i - 1u) * ch + c] + ek_rng_range(rng, -40, 40) : (s32)(ek_rng_u32(rng) & 255u); break;
        default: v = c == 3u ? (ek_rng_below(rng, 8) == 0 ? (s32)(ek_rng_u32(rng) & 255u) : 255) : (s32)((x * 5u + y) & 255u); break;
      }
      px[i * ch + c] = (u8)v;
    }
  }
}

static void test_qoi(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_rng_t rng = ek_rng_seed(42, 1);
  for (u32 i = 0; i < 100000u; i++) { // the one-multiply hash is the formula
    u32 px = ek_rng_u32(&rng);
    CHECK(ek_qoi_hash(px) == ((px & 255u) * 3u + (px >> 8 & 255u) * 5u + (px >> 16 & 255u) * 7u + (px >> 24) * 11u) % 64u);
  }
  u32 crc = 0;
  for (u32 kind = 0; kind < 6; kind++) {
    for (u32 ch = 3; ch <= 4; ch++) {
      for (u32 s = 0; s < 12; s++) {
        ek_temp_t t = ek_temp_begin(arena);
        u32 w = s < 4 ? s + 1u : 1u + ek_rng_below(&rng, 200), h = s < 4 ? 1u : 1u + ek_rng_below(&rng, 200);
        u8 *px = ek_arena_push(arena, (u64)w * h * ch, 16);
        qoi_test_image(&rng, kind, w, h, ch, px);
        ek_qoi_desc_t desc = { w, h, ch, (ek_qoi_colorspace_t)(s & 1u) };
        sp_mem_slice_t file = ek_qoi_encode(arena, px, &desc);
        CHECK(file.len > EK_QOI_HEADER_SIZE + EK_QOI_END_SIZE && file.len <= ek_qoi_encode_max_bytes(&desc));
        crc = ek_crc32(crc, file.data, file.len);
        ek_qoi_desc_t got;
        CHECK(ek_qoi_info(file, &got) == EK_OK && got.width == w && got.height == h && got.channels == ch && got.colorspace == desc.colorspace);
        u8 *back = ek_arena_push(arena, (u64)w * h * 4u, 16);
        CHECK(ek_qoi_decode(file, 0, back, (u64)w * h * ch, &got) == EK_OK && EK_MEM_EQ(back, px, (u64)w * h * ch));
        CHECK(ek_qoi_decode(file, 7u - ch, back, (u64)w * h * 4u, &got) == EK_OK); // the other channel count
        for (u64 i = 0; i < (u64)w * h; i++) {
          u32 oc = 7u - ch;
          CHECK(EK_MEM_EQ(back + i * oc, px + i * ch, 3) && (oc == 3u || back[i * oc + 3u] == 255u));
          if (*failures) break;
        }
        ek_temp_end(t);
      }
    }
  }
  // The bytes the reference encoder (qoi.h) wrote for the same pictures, checked 2026-12-02.
  CHECK(crc == 1896328986u);

  // Bad input: every error is a value, never a read out of bounds.
  u8 px[64 * 4];
  qoi_test_image(&rng, 4, 8, 8, 4, px);
  ek_qoi_desc_t desc = { 8, 8, 4, EK_QOI_SRGB }, got;
  sp_mem_slice_t file = ek_qoi_encode(arena, px, &desc);
  u8 out[64 * 4];
  CHECK(ek_qoi_decode(file, 4, out, sizeof(out) - 1u, &got) == EK_ERR_INVALID_ARGUMENT);
  CHECK(ek_qoi_decode(file, 2, out, sizeof(out), &got) == EK_ERR_INVALID_ARGUMENT);
  CHECK(ek_qoi_decode((sp_mem_slice_t){ file.data, file.len - 1u }, 4, out, sizeof(out), &got) == EK_ERR_INVALID_DATA); // the marker cut
  CHECK(ek_qoi_encode_into(px, &desc, out, ek_qoi_encode_max_bytes(&desc) - 1u) == 0);
  CHECK(ek_qoi_encode_max_bytes(&(ek_qoi_desc_t){ 8, 8, 5, EK_QOI_SRGB }) == 0 && ek_qoi_encode_max_bytes(&(ek_qoi_desc_t){ 0, 8, 4, EK_QOI_SRGB }) == 0);
  CHECK(ek_qoi_encode(arena, px, &(ek_qoi_desc_t){ 8, 8, 4, (ek_qoi_colorspace_t)2 }).len == 0);
  u8 *bad = ek_arena_push(arena, file.len, 16);
  static const struct { u32 at; u8 value; ek_err_t err; } breaks[] = {
    { 0, 'x', EK_ERR_INVALID_DATA }, { 12, 5, EK_ERR_INVALID_DATA }, { 13, 2, EK_ERR_INVALID_DATA }, // magic, channels, colorspace
    { 7, 0, EK_ERR_INVALID_DATA }, { 5, 1, EK_ERR_INVALID_DATA }, // no width; more pixels than the ops could make
    { 4, 0x7F, EK_ERR_UNSUPPORTED }, // past the format's 400 million pixels
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(breaks); i++) {
    EK_MEM_COPY(bad, file.data, file.len);
    bad[breaks[i].at] = breaks[i].value;
    CHECK(ek_qoi_info((sp_mem_slice_t){ bad, file.len }, &got) == breaks[i].err);
  }
  EK_MEM_COPY(bad, file.data, file.len);
  bad[file.len - 1u] = 0; // the end marker
  CHECK(ek_qoi_decode((sp_mem_slice_t){ bad, file.len }, 4, out, sizeof(out), &got) == EK_ERR_INVALID_DATA);
  for (u32 round = 0; round < 3000u; round++) { // random damage and cuts
    EK_MEM_COPY(bad, file.data, file.len);
    for (u32 k = 0; k <= round % 5u; k++) bad[ek_rng_below(&rng, (u32)file.len)] = (u8)ek_rng_u32(&rng);
    u64 len = round % 3u ? file.len : ek_rng_below(&rng, (u32)file.len + 1u);
    if (ek_qoi_info((sp_mem_slice_t){ bad, len }, &got) == EK_OK && (u64)got.width * got.height * 4u <= sizeof(out)) {
      ek_qoi_decode((sp_mem_slice_t){ bad, len }, 4, out, sizeof(out), &got);
    }
  }
  ek_arena_destroy(arena);
}

static void test_images(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256)), *scratch = ek_arena_create(EK_MB(64)), *lanes = ek_arena_create(EK_MB(1));
  ek_lane_group_t *one = ek_lane_group_create(lanes, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_image_t none = {0}, pic = image_test_picture(arena, 61, 47);
  // The empty image goes through everything.
  CHECK(!ek_image_valid(ek_image_resize(arena, none, 4, 4, EK_RESIZE_AREA)) && !ek_image_valid(ek_image_turn(arena, none, 1)) &&
        !ek_image_valid(ek_image_copy(arena, none, (ek_image_rect_t){0}, EK_RED)) && !ek_image_valid(ek_image_make(arena, 0, 5, EK_RED)));
  ek_image_flip(none, true, true);
  ek_image_adjust(none, &(ek_image_adjust_t){ .exposure = 1 });
  ek_image_replace(none, EK_RED, EK_BLUE, 0.1f);
  ek_image_channel(none, EK_CHANNEL_RED, pic, EK_CHANNEL_RED, false);
  ek_image_channel(pic, EK_CHANNEL_RED, none, EK_CHANNEL_RED, false);
  ek_image_draw(none, pic, 0, 0);
  ek_image_draw(pic, none, 0, 0);
  ek_image_fill_rect(none, (ek_image_rect_t){ 0, 0, 5, 5 }, EK_RED, EK_IMAGE_OVER);
  CHECK(!ek_image_bounds(none, 0).width && ek_image_sample(none, 1, 1).a == 0 && ek_image_at(none, 0, 0).a == 0 && !ek_image_encode(arena, scratch, none, NULL).len);
  // Files.
  for (u32 f = 0; f < EK_IMAGE_FORMATS; f++) {
    sp_mem_slice_t file = ek_image_encode(arena, scratch, pic, &(ek_image_encode_t){ .format = (ek_image_format_t)f, .quality = 100 });
    ek_image_t back;
    CHECK(file.len > 100 && ek_image_decode(arena, scratch, file, &back) == EK_OK && back.width == 61 && back.height == 47);
    u32 off = 0;
    if (f == EK_IMAGE_GIF) continue; // 255 colours: test_image_filters'
    for (u32 i = 0; i < 61u * 47u; i++) {
      for (u32 c = 0; c < (f == EK_IMAGE_PNG ? 4u : 3u); c++) off = EK_MAX(off, (u32)ek_abs((s32)back.rgba[i * 4u + c] - pic.rgba[i * 4u + c]));
    }
    CHECK(off <= (f == EK_IMAGE_JPEG ? 30u : 0u));
  }
  // Shape: flips and turns undo themselves; a crop is the pixels; a larger canvas is filled.
  ek_image_t a = ek_image_copy(arena, pic, (ek_image_rect_t){0}, EK_BLANK);
  CHECK(image_same(a, pic) && a.rgba != pic.rgba);
  ek_image_flip(a, true, false);
  CHECK(EK_MEM_EQ(a.rgba, pic.rgba + 60 * 4, 4) && !image_same(a, pic));
  ek_image_flip(a, true, true);
  ek_image_flip(a, false, true);
  CHECK(image_same(a, pic));
  ek_image_t t = ek_image_turn(arena, pic, 1);
  CHECK(t.width == 47 && t.height == 61 && EK_MEM_EQ(t.rgba + 46 * 4, pic.rgba, 4)); // clockwise: the top left goes to the top right
  CHECK(image_same(ek_image_turn(arena, t, -1), pic) && image_same(ek_image_turn(arena, t, 3), pic));
  t = ek_image_copy(arena, pic, (ek_image_rect_t){ -2, 40, 10, 10 }, EK_GREEN);
  CHECK(t.width == 10 && color_near(ek_image_at(t, 0, 0), EK_GREEN, 0) && color_near(ek_image_at(t, 2, 0), ek_image_at(pic, 0, 40), 0) && color_near(ek_image_at(t, 5, 8), EK_GREEN, 0));
  ek_image_rect_t hole = ek_image_bounds(pic, 0);
  CHECK(hole.x == 1 && hole.y == 0 && hole.width == 60 && hole.height == 47); // column 0 has alpha 0
  // Resizing: a flat colour stays it under every filter; light is kept (black and white halves average to 188, not 128);
  // transparent pixels lend no colour.
  ek_image_t flat = ek_image_make(arena, 31, 17, EK_COLOR(200, 100, 50, 180)), bars = ek_image_checker(arena, 64, 64, 1, EK_BLACK, EK_WHITE);
  for (u32 f = 0; f < EK_RESIZE_FILTERS; f++) {
    ek_image_t r = ek_image_resize(arena, flat, 50, 9, (ek_resize_filter_t)f);
    CHECK(r.width == 50 && r.height == 9);
    for (u32 i = 0; i < 450u; i++) CHECK(color_near(ek_image_at(r, (s32)(i % 50u), (s32)(i / 50u)), EK_COLOR(200, 100, 50, 180), 1));
    if (f != EK_RESIZE_NEAREST) CHECK(color_near(ek_image_at(ek_image_resize(arena, bars, 8, 8, (ek_resize_filter_t)f), 4, 4), EK_COLOR(188, 188, 188, 255), 3));
  }
  ek_image_t halves = ek_image_make(arena, 64, 8, EK_COLOR(0, 255, 0, 0));
  ek_image_fill_rect(halves, (ek_image_rect_t){ 32, 0, 32, 8 }, EK_RED, EK_IMAGE_REPLACE);
  ek_image_t small_one = ek_image_resize(arena, halves, 9, 1, EK_RESIZE_MITCHELL);
  for (s32 x = 0; x < 9; x++) CHECK(ek_image_at(small_one, x, 0).a == 0 || color_near(ek_image_at(small_one, x, 0), (ek_color_t){ 230, 41, 55, ek_image_at(small_one, x, 0).a }, 2));
  ek_image_t big = ek_image_resize(arena, pic, 122, 94, EK_RESIZE_NEAREST);
  CHECK(color_near(ek_image_at(big, 101, 61), ek_image_at(pic, 50, 30), 0) && image_same(ek_image_resize(arena, big, 61, 47, EK_RESIZE_NEAREST), pic));
  // A down and up keeps a smooth picture close.
  const ek_color_t sky[3] = { EK_COLOR(30, 40, 120, 255), EK_COLOR(240, 160, 90, 255), EK_COLOR(20, 20, 30, 255) };
  ek_image_t smooth = ek_image_gradient(arena, 128, 96, &(ek_image_gradient_t){ .kind = EK_IMAGE_RADIAL, .colors = sky, .count = 3 });
  ek_image_t again = ek_image_resize(arena, ek_image_resize(arena, smooth, 64, 48, EK_RESIZE_LANCZOS), 128, 96, EK_RESIZE_LANCZOS);
  u32 far_off = 0;
  for (s32 y = 2; y < 94; y++) for (s32 x = 2; x < 126; x++) far_off += !color_near(ek_image_at(again, x, y), ek_image_at(smooth, x, y), 8);
  CHECK(far_off < 40u); // around the middle's point
  // Gradients: the ends and the middle.
  ek_image_t lin = ek_image_gradient(arena, 3, 101, &(ek_image_gradient_t){ .colors = sky, .count = 3 });
  CHECK(color_near(ek_image_at(lin, 1, 0), sky[0], 4) && color_near(ek_image_at(lin, 1, 50), sky[1], 2) && color_near(ek_image_at(lin, 1, 100), sky[2], 4));
  CHECK(color_near(ek_image_at(ek_image_gradient(arena, 9, 9, &(ek_image_gradient_t){ .kind = EK_IMAGE_CONIC, .colors = sky, .count = 3 }), 8, 4), sky[0], 3));
  CHECK(color_near(ek_image_at(ek_image_gradient(arena, 9, 9, &(ek_image_gradient_t){ .kind = EK_IMAGE_SQUARE, .colors = sky, .count = 3 }), 4, 4), sky[0], 0));
  // Adjusting by nothing changes nothing; each knob does its own.
  a = ek_image_copy(arena, pic, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_adjust(a, &(ek_image_adjust_t){0});
  CHECK(image_same(a, pic));
  a = ek_image_make(arena, 1, 1, EK_COLOR(100, 100, 100, 200));
  ek_image_adjust(a, &(ek_image_adjust_t){ .exposure = 1 });
  CHECK(color_near(ek_image_at(a, 0, 0), EK_COLOR(137, 137, 137, 200), 1)); // twice the light
  a = ek_image_make(arena, 1, 1, EK_RED);
  ek_image_adjust(a, &(ek_image_adjust_t){ .saturation = -1 });
  ek_color_t grey = ek_image_at(a, 0, 0);
  CHECK(ek_abs((s32)grey.r - grey.g) <= 1 && ek_abs((s32)grey.b - grey.g) <= 1 && grey.r > 80 && grey.r < 160);
  a = ek_image_make(arena, 1, 1, EK_RED);
  ek_image_adjust(a, &(ek_image_adjust_t){ .hue = 360 });
  CHECK(color_near(ek_image_at(a, 0, 0), EK_RED, 2));
  ek_image_adjust(a, &(ek_image_adjust_t){ .invert = true });
  CHECK(color_near(ek_image_at(a, 0, 0), EK_COLOR(25, 214, 200, 255), 2));
  a = ek_image_make(arena, 1, 1, EK_COLOR(200, 200, 200, 255));
  ek_image_adjust(a, &(ek_image_adjust_t){ .white = 0.5f });
  CHECK(color_near(ek_image_at(a, 0, 0), EK_WHITE, 0));
  a = ek_image_make(arena, 2, 1, EK_RED);
  ek_image_set(a, 1, 0, EK_BLUE);
  ek_image_replace(a, EK_RED, EK_GREEN, 0.1f);
  CHECK(color_near(ek_image_at(a, 0, 0), EK_GREEN, 1) && color_near(ek_image_at(a, 1, 0), EK_BLUE, 0));
  ek_image_channel(a, EK_CHANNEL_ALPHA, bars, EK_CHANNEL_LUMA, true);
  CHECK(ek_image_at(a, 0, 0).a == 255 && ek_image_at(a, 1, 0).a == 0);
  // Drawing. A whole-pixel draw of opaque pixels copies them; the same turned a full circle; half alpha is half the light.
  ek_image_t sheet = ek_image_make(arena, 80, 80, EK_WHITE), solid = ek_image_copy(arena, pic, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_channel(solid, EK_CHANNEL_ALPHA, none, EK_CHANNEL_ONE, false);
  ek_image_draw(sheet, solid, 10, 20);
  CHECK(image_same(ek_image_copy(arena, sheet, (ek_image_rect_t){ 10, 20, 61, 47 }, EK_BLANK), solid) && color_near(ek_image_at(sheet, 9, 20), EK_WHITE, 0) && color_near(ek_image_at(sheet, 71, 66), EK_WHITE, 0));
  ek_image_t turned = ek_image_make(arena, 80, 80, EK_WHITE);
  ek_image_draw_pro(turned, solid, &(ek_image_draw_t){ .position = { 10, 20 }, .rotation = 360 });
  far_off = 0;
  for (s32 y = 0; y < 80; y++) for (s32 x = 0; x < 80; x++) far_off += !color_near(ek_image_at(turned, x, y), ek_image_at(sheet, x, y), 2);
  CHECK(far_off == 0);
  ek_image_t quarter = ek_image_make(arena, 47, 61, EK_BLANK);
  ek_image_draw_pro(quarter, solid, &(ek_image_draw_t){ .position = { 47, 0 }, .rotation = 90, .nearest = true });
  CHECK(image_same(quarter, ek_image_turn(arena, solid, 1)));
  ek_image_t grown = ek_image_make(arena, 122, 94, EK_BLANK);
  ek_image_draw_pro(grown, solid, &(ek_image_draw_t){ .scale = { 2, 2 }, .nearest = true });
  CHECK(image_same(grown, ek_image_resize(arena, solid, 122, 94, EK_RESIZE_NEAREST)));
  ek_image_t shade = ek_image_make(arena, 4, 4, EK_WHITE), ink = ek_image_make(arena, 4, 4, EK_COLOR(0, 0, 0, 128));
  ek_image_draw(shade, ink, 1, 1);
  CHECK(color_near(ek_image_at(shade, 2, 2), EK_COLOR(187, 187, 187, 255), 1) && color_near(ek_image_at(shade, 0, 0), EK_WHITE, 0));
  // A mask and a clip: only there.
  ek_image_t mask = ek_image_make(arena, 4, 4, EK_BLANK);
  ek_image_set(mask, 2, 1, EK_BLACK);
  shade = ek_image_make(arena, 4, 4, EK_WHITE);
  ek_image_draw_pro(shade, ink, &(ek_image_draw_t){ .mask = mask, .tint = EK_COLOR(255, 255, 255, 255) });
  CHECK(color_near(ek_image_at(shade, 2, 1), EK_COLOR(187, 187, 187, 255), 1) && color_near(ek_image_at(shade, 1, 1), EK_WHITE, 0));
  ek_image_draw_pro(shade, ink, &(ek_image_draw_t){ .clip = { 0, 0, 1, 1 } });
  CHECK(color_near(ek_image_at(shade, 0, 0), EK_COLOR(187, 187, 187, 255), 1) && color_near(ek_image_at(shade, 1, 0), EK_WHITE, 0));
  // Blend modes on opaque pixels, in light.
  const ek_color_t want[EK_IMAGE_BLENDS] = { EK_COLOR(137, 137, 137, 255), EK_COLOR(137, 137, 137, 255), EK_COLOR(186, 186, 186, 255), EK_COLOR(0, 0, 0, 255),
    EK_COLOR(71, 71, 71, 255), EK_COLOR(176, 176, 176, 255), EK_COLOR(99, 99, 99, 255), EK_COLOR(137, 137, 137, 255), EK_COLOR(137, 137, 137, 255),
    EK_COLOR(0, 0, 0, 255), EK_COLOR(0, 0, 0, 0), EK_COLOR(137, 137, 137, 255) };
  for (u32 b = 0; b < EK_IMAGE_BLENDS; b++) {
    ek_image_t px = ek_image_make(arena, 1, 1, EK_COLOR(137, 137, 137, 255)); // 0.25 of the light
    ek_image_fill_rect(px, (ek_image_rect_t){ 0, 0, 1, 1 }, EK_COLOR(137, 137, 137, 255), (ek_image_blend_t)b);
    if (!color_near(ek_image_at(px, 0, 0), want[b], 3)) EK_LOG(EK_LOG_ERROR, "test", "blend {}: {}", sp_fmt_cstr(ek_image_blend_name((ek_image_blend_t)b)), sp_fmt_uint(ek_image_at(px, 0, 0).r));
    CHECK(color_near(ek_image_at(px, 0, 0), want[b], 3));
  }
  // Anything thrown at a draw stays inside.
  for (u32 i = 0; i < 400u; i++) {
    f32 r[8];
    for (u32 k = 0; k < 8u; k++) r[k] = (ek_hash_rand_f32(i, k) - 0.5f) * (ek_hash_rand_f32(i, k + 20u) < 0.1f ? 1e7f : 200.0f);
    ek_image_draw_pro(turned, pic, &(ek_image_draw_t){ .src = { (s32)r[0], (s32)r[1], (s32)r[2], (s32)r[3] }, .position = { r[4], r[5] }, .origin = { r[6], r[7] },
      .scale = { r[0] * 0.02f, r[1] * 0.02f }, .rotation = r[2], .nearest = i & 1u, .blend = (ek_image_blend_t)(i % EK_IMAGE_BLENDS) });
  }
  // One hash on every platform, and on any lane count.
  image_lanes_t alone = { arena, 0 }, wide = { arena, 0 };
  image_lanes_body(&alone);
  ek_lane_group_t *three = ek_lane_group_create(lanes, 3);
  ek_lane_group_start(three, image_lanes_body, &wide);
  image_lanes_body(&wide);
  ek_lane_group_join(three);
  ek_lane_group_destroy(three);
  CHECK(alone.crc == wide.crc);
  CHECK(alone.crc == 747699975u); // on every platform
  ek_lane_group_destroy(one);
  ek_arena_destroy(lanes);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);
}

static f32 image_light(ek_image_t i) { // all of it, linear, premultiplied
  f64 sum = 0;
  for (u64 k = 0; k < (u64)i.width * i.height; k++) sum += (f64)(ek_srgb_linear[i.rgba[k * 4u + 1u]] * (f32)i.rgba[k * 4u + 3u] / 255.0f);
  return (f32)sum;
}
static f32 image_area(ek_image_t i) { // of its alpha
  f64 sum = 0;
  for (u64 k = 0; k < (u64)i.width * i.height; k++) sum += (f64)i.rgba[k * 4u + 3u] / 255.0;
  return (f32)sum;
}

static void image_filters_body(void *ctx) {
  image_lanes_t *t = ctx;
  if (ek_lane_idx() == 0) {
    ek_image_t pic = image_test_picture(t->arena, 220, 150), out;
    const f32 emboss[9] = { -2, -1, 0, -1, 1, 1, 0, 1, 2 };
#define STEP(x) do { out = ek_image_copy(t->arena, pic, (ek_image_rect_t){0}, EK_BLANK); x; t->crc = t->crc * 31u + image_crc(out); } while (0)
    STEP(ek_image_blur(t->arena, out, 3.3f));
    STEP(ek_image_blur(t->arena, out, 40.0f));
    STEP(ek_image_sharpen(t->arena, out, 1.5f, 0.8f));
    STEP(ek_image_convolve(t->arena, out, emboss, 3, 3, 0, 0));
    STEP(ek_image_bleed(t->arena, out));
    STEP(out = ek_image_field(t->arena, pic, 8));
    STEP(out = ek_image_outline(t->arena, pic, &(ek_image_outline_t){ .width = 5, .softness = 2, .color = EK_RED }));
    STEP(out = ek_image_normal_map(t->arena, pic, 2, true));
    STEP(out = ek_image_select(t->arena, pic, 100, 70, 0.2f, true));
    ek_color_t palette[24];
    u32 n = ek_image_palette(t->arena, pic, palette, 24);
    t->crc = t->crc * 31u + ek_crc32(0, palette, n * 4u);
    for (u32 d = 0; d < EK_DITHERS; d++) STEP(ek_image_quantize(t->arena, out, palette, n, (ek_dither_t)d));
    ek_shape_t star = ek_shape_make(t->arena, 128);
    ek_shape_svg_path(&star, sp_str_lit("M110 5 L160 140 L20 50 L200 50 L60 140 Z M30 30 Q60 -20 90 60 A20 20 0 0 1 50 80 Z"));
    ek_curve_t curves[128];
    u32 c = ek_shape_fill_curves(&star, curves, 128);
    const ek_color_t sky[2] = { EK_COLOR(30, 40, 120, 200), EK_COLOR(240, 160, 90, 255) };
    STEP(ek_image_fill_curves(t->arena, out, curves, c, &(ek_image_paint_t){ .gradient = &(ek_image_gradient_t){ .colors = sky, .count = 2 }, .even_odd = true }));
#undef STEP
  }
  ek_lane_sync();
}

#if !defined(EK_NO_PHYSICS)
  #include "physics/phys2d_tests.c"
#else
static void test_phys2d(u32 *failures) { (void)failures; }
#endif

#if !defined(EK_NO_WORLD)
  #include "world/world_tests.c"
#else
static void test_world(u32 *failures) { (void)failures; }
#endif

static void test_image_filters(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256)), *scratch = ek_arena_create(EK_MB(128)), *lanes = ek_arena_create(EK_MB(1));
  ek_lane_group_t *one = ek_lane_group_create(lanes, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_image_t none = {0}, pic = image_test_picture(arena, 61, 47);
  // Blur: a dot becomes a Gaussian of that size with the same light in it; a flat picture stays; wide ones too.
  const f32 sigmas[4] = { 1.0f, 2.5f, 11.0f, 30.0f };
  for (u32 k = 0; k < 4u; k++) {
    u32 side = (u32)(sigmas[k] * 10.0f) | 1u;
    ek_image_t dot = ek_image_make(arena, side, side, EK_BLANK);
    s32 m = (s32)side / 2, r = (s32)ek_ceilf(sigmas[k] * 0.4f);
    ek_image_fill_rect(dot, (ek_image_rect_t){ m - r, m - r, 2 * r + 1, 2 * r + 1 }, EK_WHITE, EK_IMAGE_REPLACE);
    f32 before = image_area(dot);
    ek_image_blur(scratch, dot, sigmas[k]);
    f64 sum = 0, spread = 0;
    for (s32 y = 0; y < (s32)side; y++) {
      for (s32 x = 0; x < (s32)side; x++) {
        f64 a = (f64)ek_image_at(dot, x, y).a;
        sum += a;
        spread += a * (f64)((x - m) * (x - m));
      }
    }
    f32 want = ek_sqrtf(sigmas[k] * sigmas[k] + (f32)((2 * r + 1) * (2 * r + 1) - 1) / 12.0f), got_sigma = ek_sqrtf((f32)(spread / sum));
    if (ek_absf(got_sigma / want - 1.0f) > 0.08f || ek_absf(image_area(dot) / before - 1.0f) > 0.08f) EK_LOG(EK_LOG_ERROR, "test", "blur {}: sigma {} of {}, area {} of {}", sp_fmt_float((f64)sigmas[k]), sp_fmt_float((f64)got_sigma), sp_fmt_float((f64)want), sp_fmt_float((f64)image_area(dot)), sp_fmt_float((f64)before));
    CHECK(ek_absf(got_sigma / want - 1.0f) <= 0.08f && ek_absf(image_area(dot) / before - 1.0f) <= 0.08f);
    ek_image_t flat = ek_image_make(arena, 40, 30, EK_COLOR(90, 180, 30, 140));
    ek_image_blur(scratch, flat, sigmas[k]);
    for (u32 i = 0; i < 1200u; i++) CHECK(color_near(ek_image_at(flat, (s32)(i % 40u), (s32)(i / 40u)), EK_COLOR(90, 180, 30, 140), 1));
  }
  ek_image_t edge = ek_image_make(arena, 20, 1, EK_COLOR(60, 60, 60, 255)), sharp;
  ek_image_fill_rect(edge, (ek_image_rect_t){ 10, 0, 10, 1 }, EK_COLOR(200, 200, 200, 255), EK_IMAGE_REPLACE);
  sharp = ek_image_copy(arena, edge, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_sharpen(scratch, sharp, 1.5f, 1.0f);
  CHECK(ek_image_at(sharp, 9, 0).r < 60 && ek_image_at(sharp, 10, 0).r > 200 && ek_image_at(sharp, 1, 0).r == 60);
  const f32 same[9] = { 0, 0, 0, 0, 1, 0, 0, 0, 0 }, box[9] = { 1, 1, 1, 1, 1, 1, 1, 1, 1 };
  sharp = ek_image_copy(arena, edge, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_convolve(scratch, sharp, same, 3, 3, 0, 0);
  CHECK(image_same(sharp, edge));
  ek_image_convolve(scratch, sharp, box, 3, 3, 0, 0);
  CHECK(ek_image_at(sharp, 5, 0).r == 60 && ek_image_at(sharp, 9, 0).r > 100 && ek_image_at(sharp, 9, 0).r < 160);
  // Distances: a disc's field and outline, to a fifth of a pixel.
  ek_image_t disc = ek_image_make(arena, 64, 64, EK_BLANK);
  ek_shape_t ring = ek_shape_make(arena, 64);
  ek_shape_circle(&ring, (ek_vec2_t){ 32, 32 }, 20);
  ek_curve_t curves[128];
  u32 n = ek_shape_fill_curves(&ring, curves, 128);
  ek_image_fill_curves(scratch, disc, curves, n, &(ek_image_paint_t){ .color = EK_GREEN });
  CHECK(ek_absf(image_area(disc) - EK_PI * 400.0f) < 1.5f);
  ek_image_t field = ek_image_field(arena, disc, 8);
  CHECK(field.width == 80 && field.height == 80);
  f32 worst = 0;
  for (s32 y = 0; y < 80; y++) {
    for (s32 x = 0; x < 80; x++) {
      f32 dx = (f32)x + 0.5f - 40.0f, dy = (f32)y + 0.5f - 40.0f, d = 20.0f - ek_sqrtf(dx * dx + dy * dy);
      if (ek_absf(d) < 7.0f) worst = EK_MAX(worst, ek_absf(((f32)ek_image_at(field, x, y).a / 255.0f - 0.5f) * 16.0f - d));
    }
  }
  if (worst > 0.6f) EK_LOG(EK_LOG_ERROR, "test", "field off by {} pixels", sp_fmt_float((f64)worst));
  CHECK(worst <= 0.6f);
  ek_image_t glow = ek_image_outline(arena, disc, &(ek_image_outline_t){ .width = 6, .color = EK_RED });
  CHECK(ek_absf(image_area(glow) - EK_PI * 26.0f * 26.0f) < 30.0f && color_near(ek_image_at(glow, 39, 39), EK_GREEN, 0) && ek_image_at(glow, 39, 39 - 23).r > 200);
  glow = ek_image_outline(arena, disc, &(ek_image_outline_t){ .width = 6, .color = EK_RED, .only = true });
  CHECK(ek_image_at(glow, 39, 39).a == 0 && color_near(ek_image_at(glow, 39, 39 - 23), EK_RED, 0));
  // Bleeding: transparent pixels take the nearest colour, nothing seen changes.
  ek_image_t bled = ek_image_make(arena, 40, 40, EK_BLANK);
  ek_image_set(bled, 5, 5, EK_RED);
  ek_image_set(bled, 30, 33, EK_BLUE);
  ek_image_t seen = ek_image_copy(arena, bled, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_bleed(scratch, bled);
  ek_image_diff_t diff;
  ek_image_diff(arena, seen, bled, &diff);
  u32 wrong = 0;
  for (s32 y = 0; y < 40; y++) {
    for (s32 x = 0; x < 40; x++) {
      s32 a = (x - 5) * (x - 5) + (y - 5) * (y - 5), b = (x - 30) * (x - 30) + (y - 33) * (y - 33);
      ek_color_t c = ek_image_at(bled, x, y), want = a < b ? EK_RED : EK_BLUE;
      wrong += a != b && (c.r != want.r || c.g != want.g);
    }
  }
  CHECK(diff.largest == 0 && diff.same_size && wrong == 0);
  ek_image_bleed(scratch, ek_image_make(arena, 5, 5, EK_BLANK)); // nothing to spread
  // Normal maps: flat is straight up; a slope to the right leans left; y points up the picture.
  ek_image_t slope = ek_image_make(arena, 16, 16, EK_BLACK), normal;
  for (s32 y = 0; y < 16; y++) for (s32 x = 0; x < 16; x++) ek_image_set(slope, x, y, EK_COLOR((u8)(x * 8), (u8)(x * 8), (u8)(x * 8), 255));
  normal = ek_image_normal_map(arena, slope, 1, false);
  CHECK(ek_image_at(normal, 8, 8).r < 110 && ek_image_at(normal, 8, 8).g == 128 && ek_image_at(normal, 8, 8).b > 200);
  normal = ek_image_normal_map(arena, ek_image_turn(arena, slope, 1), 1, false); // rising downwards
  CHECK(ek_image_at(normal, 8, 8).r == 128 && ek_image_at(normal, 8, 8).g > 140);
  CHECK(color_near(ek_image_at(ek_image_normal_map(arena, ek_image_make(arena, 4, 4, EK_GRAY), 5, true), 2, 2), EK_COLOR(128, 128, 255, 255), 0));
  // Selections.
  ek_image_t map = ek_image_make(arena, 30, 10, EK_WHITE);
  ek_image_fill_rect(map, (ek_image_rect_t){ 10, 0, 5, 10 }, EK_BLACK, EK_IMAGE_REPLACE);
  CHECK(image_area(ek_image_select(arena, map, 2, 2, 0.1f, true)) == 100.0f && image_area(ek_image_select(arena, map, 2, 2, 0.1f, false)) == 250.0f &&
        image_area(ek_image_select(arena, map, 12, 2, 0.1f, true)) == 50.0f && image_area(ek_image_select(arena, map, 2, 2, 2.0f, true)) == 300.0f &&
        image_area(ek_image_select(arena, map, -1, 2, 1, true)) == 0.0f);
  // Differences.
  ek_image_t other = ek_image_copy(arena, map, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_set(other, 3, 3, EK_COLOR(255, 250, 255, 255));
  ek_image_t where = ek_image_diff(arena, map, other, &diff);
  CHECK(diff.largest == 5 && diff.pixels == 1 && diff.same_size && ek_image_at(where, 3, 3).r == 255 && ek_image_at(where, 4, 3).r < 100);
  ek_image_diff(arena, map, pic, &diff);
  CHECK(!diff.same_size && !ek_image_valid(ek_image_diff(arena, none, none, NULL)));
  // Sheets: everything is there, nothing overlaps.
  ek_image_t many[60], sheet;
  ek_image_rect_t rects[60];
  for (u32 i = 0; i < 60u; i++) many[i] = i == 7u ? none : ek_image_make(arena, 3u + ek_hash_rand(21, i) % 40u, 3u + ek_hash_rand(22, i) % 40u, ek_color_hex(ek_hash_rand(23, i) | 255u));
  sheet = ek_image_pack(arena, many, 60, 2, rects);
  CHECK(ek_image_valid(sheet) && sheet.width <= 512 && sheet.height <= 512 && rects[7].width == 0);
  for (u32 i = 0; i < 60u; i++) {
    if (i == 7u) continue;
    CHECK(image_same(ek_image_copy(arena, sheet, rects[i], EK_BLANK), many[i]));
    for (u32 j = 0; j < i; j++) {
      CHECK(j == 7u || rects[i].x >= rects[j].x + rects[j].width + 2 || rects[j].x >= rects[i].x + rects[i].width + 2 ||
            rects[i].y >= rects[j].y + rects[j].height + 2 || rects[j].y >= rects[i].y + rects[i].height + 2);
    }
  }
  CHECK(!ek_image_valid(ek_image_pack(arena, many, 0, 0, rects)) && !ek_image_valid(ek_image_pack(arena, &none, 1, 0, rects)));
  // Palettes: the colours that are there when they fit; close ones when not; dithering keeps the light.
  ek_image_t four = ek_image_make(arena, 32, 32, EK_RED);
  ek_image_fill_rect(four, (ek_image_rect_t){ 0, 0, 16, 16 }, EK_BLUE, EK_IMAGE_REPLACE);
  ek_image_fill_rect(four, (ek_image_rect_t){ 16, 0, 16, 16 }, EK_GREEN, EK_IMAGE_REPLACE);
  ek_image_fill_rect(four, (ek_image_rect_t){ 0, 16, 16, 16 }, EK_WHITE, EK_IMAGE_REPLACE);
  ek_color_t palette[256];
  n = ek_image_palette(scratch, four, palette, 16);
  CHECK(n == 4);
  ek_image_t quant = ek_image_copy(arena, four, (ek_image_rect_t){0}, EK_BLANK);
  ek_image_quantize(scratch, quant, palette, n, EK_DITHER_DIFFUSE);
  ek_image_diff(arena, quant, four, &diff);
  CHECK(diff.largest <= 1);
  CHECK(ek_image_palette(scratch, ek_image_make(arena, 8, 8, EK_BLANK), palette, 16) == 0 && ek_image_palette(scratch, none, palette, 16) == 0);
  ek_image_t opaque = ek_image_noise(arena, 128, 128, &(ek_noise_pattern_t){ .octaves = 4 }, 30, EK_COLOR(20, 60, 200, 255), EK_COLOR(255, 220, 90, 255));
  f32 errors[2];
  for (u32 k = 0; k < 2u; k++) {
    n = ek_image_palette(scratch, opaque, palette, k ? 32 : 4);
    CHECK(n == (k ? 28u : 4u)); // it has no more: colours less than 8 apart count as one
    quant = ek_image_copy(arena, opaque, (ek_image_rect_t){0}, EK_BLANK);
    ek_image_quantize(scratch, quant, palette, n, EK_DITHER_NONE);
    ek_image_diff(arena, quant, opaque, &diff);
    errors[k] = diff.mean;
  }
  CHECK(errors[1] < errors[0] * 0.4f && errors[1] < 3.0f);
  const ek_color_t ink[2] = { EK_BLACK, EK_WHITE };
  ek_image_t grey = ek_image_make(arena, 64, 64, EK_COLOR(137, 137, 137, 255));
  f32 light = image_light(grey);
  ek_image_quantize(scratch, grey, ink, 2, EK_DITHER_DIFFUSE);
  if (ek_absf(image_light(grey) / light - 1.0f) >= 0.03f) EK_LOG(EK_LOG_ERROR, "test", "dither: {} of {}", sp_fmt_float((f64)image_light(grey)), sp_fmt_float((f64)light));
  CHECK(ek_absf(image_light(grey) / light - 1.0f) < 0.03f); // a quarter of the dots are white
  // QOI and GIF. Fuzzed: whatever the bytes, an image or an error.
  for (u32 f = 0; f < EK_IMAGE_FORMATS; f++) {
    sp_mem_slice_t file = ek_image_encode(arena, scratch, pic, &(ek_image_encode_t){ .format = (ek_image_format_t)f });
    ek_temp_t keep = ek_temp_begin(arena);
    for (u32 i = 0; i < (f == EK_IMAGE_QOI || f == EK_IMAGE_GIF ? 600u : 60u); i++) {
      u8 *bad = ek_arena_push(arena, file.len, 16);
      EK_MEM_COPY(bad, file.data, file.len);
      for (u32 k = 0; k <= i % 5u; k++) bad[ek_hash_rand(i, k) % (k ? file.len : EK_MIN(file.len, 40u))] = (u8)ek_hash_rand(i, k + 50u);
      ek_image_anim_t got_anim;
      ek_image_decode_anim(arena, scratch, (sp_mem_slice_t){ bad, i & 1u ? file.len : ek_hash_rand(i, 99) % file.len }, &got_anim);
      ek_temp_end(keep);
    }
  }
  ek_image_frame_t film[12];
  for (u32 i = 0; i < 12u; i++) {
    film[i] = (ek_image_frame_t){ ek_image_make(arena, 50, 40, EK_BLUE), 0.033f };
    ek_image_fill_rect(film[i].image, (ek_image_rect_t){ (s32)i * 3, 10, 8, 8 }, EK_YELLOW, EK_IMAGE_REPLACE);
  }
  for (u32 round = 0; round < 2u; round++) { // opaque, then with a hole that moves
    for (u32 i = 0; round && i < 12u; i++) ek_image_fill_rect(film[i].image, (ek_image_rect_t){ (s32)i * 2, 25, 6, 6 }, EK_BLANK, EK_IMAGE_REPLACE);
    sp_mem_slice_t gif = ek_image_encode_gif(arena, scratch, film, 12, NULL);
    ek_image_anim_t back;
    CHECK(gif.len > 100 && ek_image_decode_anim(arena, scratch, gif, &back) == EK_OK && back.count == 12);
    f32 total = 0;
    for (u32 i = 0; i < back.count; i++) {
      ek_image_diff(arena, back.frames[i].image, film[i].image, &diff);
      if (diff.largest > 1) EK_LOG(EK_LOG_ERROR, "test", "gif {} frame {}: {} pixels, {}", sp_fmt_uint(round), sp_fmt_uint(i), sp_fmt_uint(diff.pixels), sp_fmt_uint(diff.largest));
      CHECK(diff.largest <= 1);
      total += back.frames[i].seconds;
    }
    CHECK(ek_absf(total - 12.0f * 0.033f) < 0.011f);
  }
  ek_image_t busy = ek_image_make(arena, 200, 150, EK_WHITE); // fills LZW's table several times over
  for (u32 i = 0; i < 30000u; i++) ek_image_put(busy.rgba + i * 4u, ek_color_hsv((f32)(ek_hash_rand(3, i) % 16u) * 22.0f, 1, 1, 1));
  sp_mem_slice_t gif = ek_image_encode_gif(arena, scratch, &(ek_image_frame_t){ .image = busy }, 1, NULL);
  ek_image_anim_t back;
  CHECK(ek_image_decode_anim(arena, scratch, gif, &back) == EK_OK && back.count == 1);
  ek_image_diff(arena, back.frames[0].image, busy, &diff);
  CHECK(diff.largest <= 4);
  film[3].image = pic;
  CHECK(ek_image_encode_gif(arena, scratch, film, 12, NULL).len == 0 && ek_image_encode_gif(arena, scratch, film, 0, NULL).len == 0);
  // Fills: areas to the pixel's fraction, holes, clips, strokes; nothing outside.
  ek_image_t page = ek_image_make(arena, 100, 100, EK_BLANK);
  ek_shape_t two = ek_shape_make(arena, 64);
  ek_shape_rect(&two, (ek_rect_t){ 10.25f, 10.5f, 40.5f, 30.25f }, 0);
  ek_shape_rect(&two, (ek_rect_t){ 20, 20, 10, 10 }, 0);
  n = ek_shape_fill_curves(&two, curves, 128);
  ek_image_fill_curves(scratch, page, curves, n, &(ek_image_paint_t){0});
  CHECK(ek_absf(image_area(page) - 40.5f * 30.25f) < 0.5f);
  page = ek_image_make(arena, 100, 100, EK_BLANK);
  ek_image_fill_curves(scratch, page, curves, n, &(ek_image_paint_t){ .even_odd = true, .clip = { 0, 0, 100, 30 } });
  CHECK(ek_absf(image_area(page) - (40.5f * 19.5f - 100.0f)) < 0.5f);
  page = ek_image_make(arena, 100, 100, EK_BLANK);
  const ek_vec2_t path[3] = { { 20, 50 }, { 80, 50 }, { 80, 80 } };
  ek_image_stroke(scratch, page, path, 3, 10, false, &(ek_image_paint_t){ .color = EK_RED });
  CHECK(ek_absf(image_area(page) - (600.0f + 300.0f + EK_PI * 25.0f * 0.5f * 2.0f - 25.0f + EK_PI * 25.0f * 0.25f)) < 6.0f && color_near(ek_image_at(page, 50, 50), EK_RED, 0));
  for (u32 i = 0; i < 300u; i++) { // anything, anywhere
    ek_curve_t wild[6];
    for (u32 k = 0; k < 6u; k++) {
      f32 v[6];
      for (u32 q = 0; q < 6u; q++) v[q] = (ek_hash_rand_f32(i * 7u + k, q) - 0.4f) * (ek_hash_rand_f32(i, q + k) < 0.1f ? 1e12f : 300.0f);
      wild[k] = (ek_curve_t){ .p0 = { v[0], v[1] }, .p1 = { v[2], v[3] }, .p2 = { v[4], v[5] }, .line = k & 1u };
    }
    ek_image_fill_curves(scratch, page, wild, 6, &(ek_image_paint_t){ .color = EK_BLUE, .blend = (ek_image_blend_t)(i % EK_IMAGE_BLENDS), .even_odd = i & 1u });
  }
  // The empty image goes through these too.
  ek_image_blur(scratch, none, 3);
  ek_image_sharpen(scratch, none, 1, 1);
  ek_image_convolve(scratch, none, box, 3, 3, 0, 0);
  ek_image_bleed(scratch, none);
  ek_image_quantize(scratch, none, ink, 2, EK_DITHER_NONE);
  ek_image_stroke(scratch, none, path, 3, 4, false, &(ek_image_paint_t){0});
  CHECK(!ek_image_valid(ek_image_field(arena, none, 4)) && !ek_image_valid(ek_image_outline(arena, none, &(ek_image_outline_t){ .width = 2 })) &&
        !ek_image_valid(ek_image_normal_map(arena, none, 1, false)) && !ek_image_valid(ek_image_select(arena, none, 0, 0, 1, true)));
  image_lanes_t alone = { arena, 0 }, wide = { arena, 0 };
  image_filters_body(&alone);
  ek_lane_group_t *three = ek_lane_group_create(lanes, 3);
  ek_lane_group_start(three, image_filters_body, &wide);
  image_filters_body(&wide);
  ek_lane_group_join(three);
  ek_lane_group_destroy(three);
  CHECK(alone.crc == wide.crc);
  CHECK(alone.crc == 2477938761u); // on every platform
  ek_lane_group_destroy(one);
  ek_arena_destroy(lanes);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);
}

// ---------------------------------------------------------------------------
// The game kit: actions, sprite clips, particles, trails, tilemaps, positional sound.

static void test_actions(u32 *failures) {
  enum { LEFT, RIGHT, UP, DOWN, JUMP, COUNT };
  static const char *const names[COUNT] = { "left", "right", "up", "down", "jump" };
  ek_actions_t map = {0};
  ek_input_t in = {0};
  CHECK(ek_action_bind(&map, JUMP, ek_bind_key(EK_KEY_SPACE)) && ek_action_bind(&map, JUMP, ek_bind_pad(EK_PAD_SOUTH)));
  CHECK(ek_action_bind(&map, JUMP, ek_bind_key(EK_KEY_SPACE)) && map.actions[JUMP].binds[2].kind == EK_BIND_NONE); // once
  ek_action_bind(&map, LEFT, ek_bind_key(EK_KEY_A));
  ek_action_bind(&map, LEFT, ek_bind_axis(EK_PAD_AXIS_LEFT_X, -1));
  ek_action_bind(&map, RIGHT, ek_bind_axis(EK_PAD_AXIS_LEFT_X, 1));
  ek_action_bind(&map, UP, ek_bind_key(EK_KEY_W));
  ek_action_bind(&map, UP, ek_bind_axis(EK_PAD_AXIS_LEFT_Y, -1));
  ek_action_bind(&map, DOWN, ek_bind_axis(EK_PAD_AXIS_LEFT_Y, 1));
  CHECK(ek_action_find(&map, ek_bind_key(EK_KEY_W)) == UP && ek_action_find(&map, ek_bind_key(EK_KEY_Q)) == EK_ACTIONS_MAX);

  in.keys[EK_KEY_SPACE] = (ek_button_t){ .down = true, .transitions = 1 };
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(ek_action_pressed(&map, JUMP) && ek_action_down(&map, JUMP) && !ek_action_released(&map, JUMP));
  in.keys[EK_KEY_SPACE].transitions = 0;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(!ek_action_pressed(&map, JUMP) && ek_action_down(&map, JUMP) && ek_absf(map.actions[JUMP].seconds - 0.1f) < 1e-6f);
  // A second button for the same action isn't a second press while the first is held.
  in.pads[3].connected = true;
  in.pads[3].buttons[EK_PAD_SOUTH] = (ek_button_t){ .down = true, .transitions = 1 };
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(!ek_action_pressed(&map, JUMP));
  in.keys[EK_KEY_SPACE] = (ek_button_t){ .transitions = 1 };
  in.pads[3].buttons[EK_PAD_SOUTH].transitions = 0;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(ek_action_down(&map, JUMP) && !ek_action_released(&map, JUMP));
  in.keys[EK_KEY_SPACE].transitions = 0;
  in.pads[3].buttons[EK_PAD_SOUTH] = (ek_button_t){ .transitions = 1 };
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(ek_action_released(&map, JUMP) && !ek_action_down(&map, JUMP));
  in.pads[3].buttons[EK_PAD_SOUTH] = (ek_button_t){ .transitions = 2 }; // a tap inside one frame
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(ek_action_pressed(&map, JUMP) && ek_action_released(&map, JUMP) && !ek_action_down(&map, JUMP));
  in.pads[3].buttons[EK_PAD_SOUTH] = (ek_button_t){0};
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(!ek_action_pressed(&map, JUMP) && !ek_action_released(&map, JUMP));

  // Sticks: a round deadzone, edges without chatter, and only the map's pad.
  in.pads[3].axes[EK_PAD_AXIS_LEFT_X] = -0.1f;
  ek_actions_apply(&map, &in, 0.1f);
  ek_vec2_t v = ek_action_vec2(&map, LEFT, RIGHT, UP, DOWN);
  CHECK(v.x == 0.0f && v.y == 0.0f && ek_action_value(&map, LEFT) == 0.0f);
  in.pads[3].axes[EK_PAD_AXIS_LEFT_X] = -1.0f;
  in.pads[3].axes[EK_PAD_AXIS_LEFT_Y] = 0.1f; // under the deadzone alone, kept in the direction
  ek_actions_apply(&map, &in, 0.1f);
  v = ek_action_vec2(&map, LEFT, RIGHT, UP, DOWN);
  CHECK(v.x < -0.99f && v.y > 0.09f && ek_absf(ek_sqrtf(v.x * v.x + v.y * v.y) - 1.0f) < 1e-5f && ek_action_pressed(&map, LEFT));
  in.pads[3].axes[EK_PAD_AXIS_LEFT_X] = -0.45f;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(ek_action_down(&map, LEFT));
  in.pads[3].axes[EK_PAD_AXIS_LEFT_X] = -0.35f;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(!ek_action_down(&map, LEFT));
  in.pads[3].axes[EK_PAD_AXIS_LEFT_X] = -0.45f;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(!ek_action_down(&map, LEFT));
  map.pad = 1;
  ek_actions_apply(&map, &in, 0.1f);
  CHECK(map.actions[LEFT].analog == 0.0f);
  map.pad = 0;
  in = (ek_input_t){0};
  in.keys[EK_KEY_A].down = in.keys[EK_KEY_W].down = true;
  ek_actions_apply(&map, &in, 0.1f);
  v = ek_action_vec2(&map, LEFT, RIGHT, UP, DOWN);
  CHECK(ek_absf(v.x * v.x + v.y * v.y - 1.0f) < 1e-5f && v.x < 0.0f && v.y < 0.0f);

  // Capture, and text there and back.
  ek_bind_t got;
  CHECK(!ek_bind_capture(&in, &got));
  in.wheel.y = -1.0f;
  CHECK(ek_bind_capture(&in, &got) && ek_bind_same(got, ek_bind_wheel(false, -1)));
  ek_action_bind(&map, DOWN, got);
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  sp_str_t text = ek_actions_write(arena, &map, names, COUNT);
  ek_actions_t back = {0};
  CHECK(ek_actions_read(&back, text, names, COUNT) == COUNT);
  for (u32 a = 0; a < COUNT; a++) CHECK(EK_MEM_EQ(back.actions[a].binds, map.actions[a].binds, sizeof(map.actions[a].binds)));
  sp_str_t odd = sp_str_lit("jump = key NOPE, , pad, key ENTER\r\nfly = key A\n\n = \nup");
  CHECK(ek_actions_read(&back, odd, names, COUNT) == 1);
  CHECK(ek_bind_same(back.actions[JUMP].binds[0], ek_bind_key(EK_KEY_ENTER)) && back.actions[JUMP].binds[1].kind == EK_BIND_NONE);
  CHECK(ek_bind_same(back.actions[UP].binds[0], ek_bind_key(EK_KEY_W)));
  for (u32 i = 0; i < 3000u; i++) { // any text
    c8 noise[64];
    for (u32 k = 0; k < 64u; k++) noise[k] = "=,\n -+jumpkeyA\xff"[ek_hash_rand(i, k) % 15u];
    ek_actions_read(&back, (sp_str_t){ .data = noise, .len = ek_hash_rand(i, 99) % 65u }, names, COUNT);
  }
  ek_arena_destroy(arena);
}

static void test_sprite_anim(u32 *failures) {
  ek_sheet_t sheet = { .cell_width = 16, .cell_height = 24, .columns = 4, .margin = 1, .spacing = 2 };
  ek_rect_t r = ek_sheet_cell(&sheet, 6);
  CHECK(r.x == 37.0f && r.y == 27.0f && r.width == 16.0f && r.height == 24.0f);
  static const u16 cells[3] = { 9, 7, 5 };
  static const f32 seconds[3] = { 0.5f, 0.25f, 0.25f };
  const ek_sprite_clip_t clips[] = { { .first = 4, .count = 4, .fps = 10 },
                                     { .count = 3, .cells = cells, .seconds = seconds, .mode = EK_CLIP_ONCE },
                                     { .first = 0, .count = 4, .fps = 10, .mode = EK_CLIP_PING_PONG } };
  ek_sprite_player_t p = {0};
  CHECK(ek_sprite_player_update(&p, clips, 3, 0.0f) == 4 && ek_sprite_player_entered(&p, 0));
  CHECK(ek_sprite_player_update(&p, clips, 3, 0.25f) == 6 && ek_sprite_player_entered(&p, 1) && ek_sprite_player_entered(&p, 2) && !ek_sprite_player_entered(&p, 0));
  CHECK(ek_sprite_player_update(&p, clips, 3, 0.2f) == 4 && ek_sprite_player_entered(&p, 0));
  ek_sprite_player_update(&p, clips, 3, 1e6f); // no matter how long the stall
  CHECK(p.time < 0.4f);
  ek_sprite_player_play(&p, 1, false);
  CHECK(ek_sprite_player_update(&p, clips, 3, 0.4f) == 9 && !p.done);
  CHECK(ek_sprite_player_update(&p, clips, 3, 0.2f) == 7);
  CHECK(ek_sprite_player_update(&p, clips, 3, 9.0f) == 5 && p.done && ek_sprite_player_entered(&p, 2));
  CHECK(ek_sprite_player_update(&p, clips, 3, 9.0f) == 5 && !p.entered);
  ek_sprite_player_play(&p, 2, false);
  static const u32 bounce[8] = { 0, 1, 2, 3, 2, 1, 0, 1 };
  bool same = true;
  for (u32 i = 0; i < 8u; i++) same &= ek_sprite_player_update(&p, clips, 3, i ? 0.1f : 0.05f) == bounce[i];
  CHECK(same && ek_absf(ek_sprite_clip_length(&clips[2]) - 0.6f) < 1e-5f);
  CHECK(ek_sprite_player_update(&(ek_sprite_player_t){ .clip = 7 }, clips, 3, 0.1f) == 0);
}

static void test_particles(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(8));
  ek_emitter_t how = { .rate = 100, .life = { 0.5f, 1.0f }, .speed = { 1, 2 }, .direction = { 0, -1, 0 }, .spread = 60, .flat = true,
                       .gravity = { 0, 10, 0 }, .size = { 2, 4 }, .frames = 4 };
  ek_particles_t p = ek_particles_make(arena, 64, 7), q = ek_particles_make(arena, 64, 7);
  CHECK(ek_particles_emit(&p, &how, (ek_vec3_t){ 5, 5, 0 }, 100) == 64 && ek_particles_emit(&q, &how, (ek_vec3_t){ 5, 5, 0 }, 64) == 64);
  bool cone = true;
  for (u32 i = 0; i < 64u; i++) {
    ek_vec3_t v = p.items[i].velocity;
    f32 speed = ek_vec3_length(v);
    cone &= v.z == 0.0f && speed > 0.999f && speed < 2.001f && -v.y / speed > 0.8659f && p.items[i].life >= 0.5f;
  }
  CHECK(cone && EK_MEM_EQ(p.items, q.items, sizeof(ek_particle_t) * 64u));
  CHECK(ek_particle_color(&p.items[0], &how).a == 255 && ek_particle_frame(&p.items[0], &how) == 0);
  ek_particles_update(&p, &how, 0.75f);
  bool ordered = p.count > 0 && p.count < 64;
  for (u32 i = 1; i < p.count; i++) ordered &= p.items[i].id > p.items[i - 1].id;
  CHECK(ordered && ek_particle_frame(&p.items[0], &how) == 3 && ek_particle_size(&p.items[0], &how) < 2.0f);
  ek_particles_update(&p, &how, 1.0f);
  CHECK(p.count == 0);
  for (u32 i = 0; i < 30u; i++) ek_particles_stream(&p, &how, (ek_vec3_t){0}, 1.0f / 60.0f);
  CHECK(p.count >= 49u && p.count <= 50u);
  ek_particles_stream(&p, &how, (ek_vec3_t){0}, 1000.0f);
  CHECK(p.count == 64u && p.owed <= 1.0f);
  how.flat = false; // the cone in 3D, about any axis
  how.direction = (ek_vec3_t){ 1, 2, -3 };
  ek_particles_clear(&p);
  ek_particles_emit(&p, &how, (ek_vec3_t){0}, 64);
  cone = true;
  for (u32 i = 0; i < 64u; i++) cone &= ek_vec3_dot(ek_vec3_normalize(p.items[i].velocity), ek_vec3_normalize(how.direction)) > 0.8659f;
  CHECK(cone);

  ek_trail_t t = {0};
  for (u32 i = 0; i < 200u; i++) ek_trail_update(&t, (ek_vec3_t){ (f32)i, 0, 0 }, 1.0f, 100.0f, 0.1f);
  f32 age;
  CHECK(t.count == EK_TRAIL_POINTS && ek_trail_point(&t, EK_TRAIL_POINTS - 1u, &age).x == 199.0f && age == 0.0f && ek_trail_point(&t, 0, &age).x == 136.0f);
  ek_trail_update(&t, (ek_vec3_t){ 199.5f, 0, 0 }, 1.0f, 100.0f, 0.1f);
  CHECK(ek_trail_point(&t, t.count - 1u, NULL).x == 199.0f); // too near for a new one
  ek_trail_update(&t, (ek_vec3_t){ 199.5f, 0, 0 }, 1.0f, 1.0f, 0.1f);
  CHECK(t.count < 12u);
  ek_arena_destroy(arena);
}

static void test_tilemap(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(1));
  ek_tilemap_t map = ek_tilemap_make(arena, 8, 6, 16.0f);
  map.origin = (ek_vec2_t){ 100, 50 };
  static const u8 kinds[2] = { EK_TILE_SOLID, EK_TILE_ONE_WAY };
  map.kinds = kinds;
  map.kind_count = 2;
  CHECK(ek_tilemap_read_csv(&map, sp_str_lit("0,0,0,0,0,0,0,0\n0,0,0,0,0,0,0,0\n0,0,0,0,2,0,0,0\n0,0,0,0,0,0,0,1\n0,0,0,0,0,0,0,1\n1,1,1,1,1,1,1,1\n")));
  CHECK(!ek_tilemap_read_csv(&(ek_tilemap_t){ .tiles = EK_PUSH_ARRAY(arena, u32, 4), .width = 4, .height = 1 }, sp_str_lit("1,2,3")));
  CHECK(ek_tilemap_kind(&map, 7, 3) == EK_TILE_SOLID && ek_tilemap_kind(&map, 4, 2) == EK_TILE_ONE_WAY && ek_tilemap_kind(&map, -1, 9) == EK_TILE_EMPTY);
  s32 x, y;
  ek_tilemap_at(&map, (ek_vec2_t){ 99.0f, 66.5f }, &x, &y);
  CHECK(x == -1 && y == 1);

  // Falls to the floor (y 50 + 5 * 16 = 130), however fast; then walks into the wall at x 212.
  ek_tile_move_t m = ek_tilemap_move(&map, (ek_rect_t){ 110, 60, 10, 20 }, (ek_vec2_t){ 0, 5000 }, false);
  CHECK(m.floor && m.box.y == 110.0f && m.box.x == 110.0f);
  m = ek_tilemap_move(&map, m.box, (ek_vec2_t){ 3, 2 }, false);
  CHECK(m.floor && !m.right && m.box.x == 113.0f && m.box.y == 110.0f);
  m = ek_tilemap_move(&map, m.box, (ek_vec2_t){ 5000, 0 }, false);
  CHECK(m.right && m.box.x == 202.0f);
  // Many small steps along the floor never catch on a tile's edge.
  ek_rect_t box = { 110, 110, 10, 20 };
  bool smooth = true;
  for (u32 i = 0; i < 400u; i++) {
    m = ek_tilemap_move(&map, box, (ek_vec2_t){ 0.3f, 0.7f }, false);
    smooth &= m.floor && (!m.right || m.box.x == 202.0f);
    box = m.box;
  }
  CHECK(smooth && box.x == 202.0f);
  // One way: up through it, down onto it, or down through it when asked. Its top: 82, x 164 to 180.
  m = ek_tilemap_move(&map, (ek_rect_t){ 165, 100, 10, 20 }, (ek_vec2_t){ 0, -45 }, false);
  CHECK(!m.ceiling && m.box.y == 55.0f);
  m = ek_tilemap_move(&map, m.box, (ek_vec2_t){ 0, 30 }, false);
  CHECK(m.floor && m.box.y == 62.0f);
  CHECK(!ek_tilemap_move(&map, m.box, (ek_vec2_t){ 0, 5 }, true).floor);
  m = ek_tilemap_move(&map, (ek_rect_t){ 110, 60, 10, 20 }, (ek_vec2_t){ -5000, -5000 }, false); // out of the map: free
  CHECK(!m.left && !m.ceiling && m.box.x == -4890.0f);

  ek_tile_hit_t h = ek_tilemap_raycast(&map, (ek_vec2_t){ 110, 100 }, (ek_vec2_t){ 1000, 0 });
  CHECK(h.hit && h.x == 7 && h.y == 3 && ek_absf(h.point.x - 212.0f) < 1e-3f && h.normal.x == -1.0f && h.normal.y == 0.0f);
  h = ek_tilemap_raycast(&map, (ek_vec2_t){ 110, -900 }, (ek_vec2_t){ 0, 2000 });
  CHECK(h.hit && h.x == 0 && h.y == 5 && ek_absf(h.point.y - 130.0f) < 1e-2f && h.normal.y == -1.0f);
  CHECK(!ek_tilemap_raycast(&map, (ek_vec2_t){ 110, 100 }, (ek_vec2_t){ 50, 0 }).hit && !ek_tilemap_raycast(&map, (ek_vec2_t){ 0, 0 }, (ek_vec2_t){ -9, 40 }).hit);
  // Random boxes: a move never ends inside a solid tile it wasn't in.
  bool clear = true;
  for (u32 i = 0; i < 5000u; i++) {
    ek_rect_t b = { 100 + ek_hash_rand_f32(1, i) * 100.0f, 50 + ek_hash_rand_f32(2, i) * 60.0f, 9, 19 };
    if (b.x + b.width > 212.0f && b.y + b.height > 98.0f) continue;
    m = ek_tilemap_move(&map, b, (ek_vec2_t){ (ek_hash_rand_f32(3, i) - 0.5f) * 300.0f, (ek_hash_rand_f32(4, i) - 0.3f) * 300.0f }, false);
    for (s32 ty = 0; ty < 6; ty++) {
      for (s32 tx = 0; tx < 8; tx++) {
        ek_rect_t t = ek_tilemap_rect(&map, tx, ty);
        if (ek_tilemap_kind(&map, tx, ty) != EK_TILE_SOLID) continue;
        clear &= m.box.x + m.box.width <= t.x + 0.05f || m.box.x >= t.x + 15.95f || m.box.y + m.box.height <= t.y + 0.05f || m.box.y >= t.y + 15.95f;
      }
    }
  }
  CHECK(clear);

  static const u8 land[9] = { 0, 1, 0, 1, 1, 1, 0, 1, 1 };
  CHECK(ek_autotile_edges(land, 3, 3, 1, 1, false) == 15 && ek_autotile_edges(land, 3, 3, 1, 0, false) == 4 && ek_autotile_edges(land, 3, 3, 1, 0, true) == 5);
  CHECK(ek_autotile_blob_mask(ek_autotile_blob(land, 3, 3, 1, 1, false)) == (1u | 4u | 8u | 16u | 64u));
  u32 pieces = 0;
  for (u32 i = 0; i < 512u; i++) { // every neighbourhood gives a piece whose mask it has
    u8 g[9];
    for (u32 k = 0; k < 9u; k++) g[k] = (u8)(k == 4 || (i >> k & 1u));
    u32 piece = ek_autotile_blob(g, 3, 3, 1, 1, false);
    pieces = EK_MAX(pieces, piece + 1u);
  }
  CHECK(pieces == 47u && ek_autotile_blob_mask(46) == 255u && ek_autotile_blob_mask(0) == 0u);
  ek_arena_destroy(arena);
}

static void test_spatial(u32 *failures, ek_arena_t *arena) {
  ek_listener_t me = {0};
  ek_spatial_t s = { .position = { 0, 0, -1 } };
  ek_spatial_mix_t m = ek_spatial_mix(&me, &s);
  CHECK(m.gain == 1.0f && m.pan == 0.0f && m.pitch == 1.0f);
  s.position = (ek_vec3_t){ 10, 0, 0 };
  m = ek_spatial_mix(&me, &s);
  CHECK(m.pan > 0.89f && m.gain < 0.11f && m.gain > 0.05f);
  me.forward = (ek_vec3_t){ 0, 0, 1 }; // turned round: the other ear
  CHECK(ek_spatial_mix(&me, &s).pan < -0.89f);
  s.position.x = 50.0f;
  CHECK(ek_spatial_mix(&me, &s).gain == 0.0f);
  f32 last = 2.0f;
  bool falls = true;
  for (f32 d = 1.0f; d < 60.0f; d += 0.5f) {
    s.position.x = d;
    f32 g = ek_spatial_mix(&me, &s).gain;
    falls &= g <= last;
    last = g;
  }
  CHECK(falls);
  s = (ek_spatial_t){ .position = { 0, 0, 20 }, .velocity = { 0, 0, -34.3f }, .doppler = 1.0f }; // coming at a tenth of sound's speed
  CHECK(ek_absf(ek_spatial_mix(&me, &s).pitch - 1.0f / 0.9f) < 1e-4f);
  s.velocity.z = 1e9f;
  m = ek_spatial_mix(&me, &s);
  CHECK(m.pitch > 0.5f && m.pitch < 1.0f);

  // Through the mixer: the place multiplies the voice's own volume, and moving it during a fade leaves the fade alone.
  static s16 pcm[48000];
  for (u32 i = 0; i < 48000u; i++) pcm[i] = 16384;
  ek_audio_sound_t sound = { .codec = EK_AUDIO_PCM16, .info = { 1, 48000, 48000 }, .pcm = pcm };
  ek_mixer_t *mixer = ek_mixer_create(arena, 48000);
  static f32 out[9600 * 2];
  audio_send(mixer, (ek_mix_cmd_t){ .op = EK_MIX_PLAY, .handle = 5, .play = { .sound = &sound, .params = { .gain = 1, .pitch = 1, .loop = true,
             .spatial = true, .space_gain = 0.5f, .space_pitch = 1 } } });
  ek_mixer_render(mixer, out, 1000);
  CHECK(audio_near(out[1998], 0.25f, 1e-4f) && audio_near(out[1999], 0.25f, 1e-4f));
  audio_send(mixer, (ek_mix_cmd_t){ .op = EK_MIX_GAIN, .handle = 5, .value = 0.0f, .ramp = 4800 });
  for (u32 i = 0; i < 6u; i++) {
    audio_send(mixer, (ek_mix_cmd_t){ .op = EK_MIX_SPACE, .handle = 5, .play = { .params = { .space_gain = 0.5f, .space_pitch = 1 } } });
    ek_mixer_render(mixer, out, 800);
    if (i == 2) CHECK(audio_near(out[1598], 0.125f, 0.004f));
  }
  CHECK(audio_near(out[1598], 0.0f, 0.002f));
}

// Navigation from the game engine's users (2026-12-27): Down goes through a scrolled list to its end before it leaves
// it, and the on-screen keyboard types into a field inside a popup. Then what a form asks of a text field.
static void test_ui_nav_lists(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_theme_t theme = ek_ui_theme_dark();
  theme.animation = 0.0f;
  static const char *const names[] = { "i0", "i1", "i2", "i3", "i4", "i5", "i6", "i7", "i8", "i9", "i10", "i11" };
  const f32 heights[] = { 100.0f, 112.0f, 128.0f };
  for (u32 h = 0; h < EK_ARRAY_COUNT(heights); h++) {
    ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
    ek_ui_set_theme(ui, &theme);
    ui_run_t r = { ui, ui_input(700, 500) };
    // Every third frame a step: the first shows the focus, 12 go down (past the last item: Done), 12 back up.
    for (u32 f = 0; f < 80; f++) {
      u32 step = f / 3u;
      ui_step(&r, f % 3u || !step || step > 25u ? 0u : step <= 13u ? EK_UI_NAV_DOWN : EK_UI_NAV_UP, 0);
      ek_ui_frame_begin(ui, &r.in);
      u32 at = 99;
      EK_UI_BOX(ui, "panel", .direction = EK_UI_COLUMN) {
        ek_ui_list_begin(ui, sp_str_lit("list"), heights[h]);
        for (u32 i = 0; i < EK_ARRAY_COUNT(names); i++) if (ek_ui_button(ui, sp_cstr_as_str(names[i])).focused) at = i;
        ek_ui_list_end(ui);
        if (ek_ui_button(ui, sp_str_lit("Done")).focused) at = 12;
      }
      ek_ui_frame_end(ui);
      if (f % 3u == 2u && step && step <= 25u) CHECK(at == (step <= 13u ? step - 1u : 25u - step));
    }
  }

  for (u32 popup = 0; popup < 2; popup++) {
    ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
    ek_ui_set_theme(ui, &theme);
    ui_run_t r = { ui, ui_input(700, 500) };
    r.in.nav_gamepad = true;
    c8 buf[32] = {0};
    for (u32 f = 0; f < 24; f++) { // show the focus, begin the field, then q, right, w
      ui_step(&r, f == 2 ? EK_UI_NAV_DOWN : f == 15 ? EK_UI_NAV_RIGHT : f == 4 || f == 12 || f == 18 ? EK_UI_NAV_ACTIVATE : 0u, 0);
      ek_ui_frame_begin(ui, &r.in);
      if (popup && !f) ek_ui_popup_open(ui, sp_str_lit("pop"), &(ek_ui_popup_t){ .anchor = { 10, 10, 100, 20 } });
      if (!popup || ek_ui_popup_begin(ui, sp_str_lit("pop"))) {
        ek_ui_text_field(ui, sp_str_lit("name"), buf, sizeof(buf));
        if (popup) ek_ui_popup_end(ui);
      }
      ek_ui_frame_end(ui);
    }
    CHECK(ek_ui_keyboard_open(ui) && ek_ui_wants_text(ui));
    CHECK(sp_str_equal_cstr(sp_cstr_as_str(buf), "qw"));
  }

  // A window that opens with its field being edited; Enter submits it, once.
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_set_theme(ui, &theme);
  ui_run_t r = { ui, ui_input(700, 500) };
  c8 buf[32] = {0};
  u32 submitted = 0;
  for (u32 f = 0; f < 8; f++) {
    ui_step(&r, 0, f == 5 ? EK_UI_KEY_ENTER : 0u);
    if (f == 3) r.in.text = sp_str_lit("ann");
    ek_ui_frame_begin(ui, &r.in);
    if (!f) ek_ui_edit_next(ui);
    submitted += ek_ui_text_field(ui, sp_str_lit("name"), buf, sizeof(buf)).submitted ? 1u : 0u;
    ek_ui_frame_end(ui);
    CHECK(ek_ui_wants_text(ui) == (f < 5));
    if (f < 5) CHECK(!submitted);
  }
  CHECK(submitted == 1 && sp_str_equal_cstr(sp_cstr_as_str(buf), "ann"));
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// Smoothed frame times (ek_frame_set_smoothing): even on a display's grid, true to the clock in sum, hitches kept.
static void test_frame_time(u32 *failures) {
  const f32 period = 1.0f / 60.0f;
  f32 owed = 0.0f, low = 1.0f, high = 0.0f;
  f64 real = 0.0, given = 0.0;
  for (u32 i = 0; i < 6000; i++) {
    // The clock read up to 2 ms late each frame.
    f32 late = 0.002f * ek_hash_rand_f32(7, i), before = i ? 0.002f * ek_hash_rand_f32(7, i - 1u) : 0.0f;
    f32 measured = period + late - before, dt = ek_frame_time(measured, period, &owed);
    real += (f64)measured;
    given += (f64)dt;
    if (i > 100) low = EK_MIN(low, dt), high = EK_MAX(high, dt);
  }
  CHECK(high - low < 0.0002f);
  CHECK(ek_absf((f32)(real - given)) < 0.004f);
  owed = 0.0f;
  CHECK(ek_absf(ek_frame_time(period * 3.02f, period, &owed) - period * 3.0f) < 0.0001f); // two frames missed
  owed = 0.0f;
  CHECK(ek_frame_time(0.0100f, period, &owed) == 0.0100f && owed == 0.0f); // off the grid: as measured
  CHECK(ek_frame_time(0.0123f, 0.0f, &owed) == 0.0123f);                   // no display known
  CHECK(ek_frame_time(0.0f, period, &owed) == 0.0f);
}

// Fonts drawn as text (text/ek_grid_font.c, the cooker's): the TrueType file loads and measures as drawn; files that
// aren't such fonts are refused, whatever is in them.
static void test_grid_font(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  sp_str_t good = sp_str_lit(
    "# test\nem 8\nascent 6\ndescent 2\nleading 1\nspace 3\ngap 1\n\n"
    "top 4 a o\n.### ###\n#..# #.#\n#..# #.#\n#..# #.#\n.### ###\n\n"
    "top 7 .acute\n.#\n#.\n\nmark .acute \xc3\xa1 a\n");
  for (u32 halves = 1; halves <= 9; halves++) {
    sp_mem_slice_t ttf = ek_grid_font_cook(arena, good, halves);
    CHECK(ttf.len > 12 && ((const u8 *)ttf.data)[1] == 1);
    ek_ttf_t font;
    CHECK(ek_ttf_open(&font, ttf, 0) == EK_OK);
    CHECK(ek_ttf_glyph(&font, 'a') && ek_ttf_glyph(&font, 'o') && ek_ttf_glyph(&font, 0xe1) && !ek_ttf_glyph(&font, 'b'));
  }
  const char *const bad[] = {
    "", "em 8\n", "em 8\nspin 3\n", "em 8\ntop 1 a\n##\n#\n", "em 8\ntop 1 a a\n# #\n", "em 99999999999\ntop 1 a\n#\n",
    "em 8\ntop 90 a\n#\n", "em 8\ntop 1 a\n# #\n", "em 8\nmark .x b a\n", "em 8\ntop 1 .m a\n. #\n\nmark .m b a\n",
    "em 8\ntop 1 .m a\n# #\n\nmark .m b\n", "em 8\ntop 1 \xf0\x9f\x98\x80\n#\n", "em 8\ngap -4\ntop 1 a\n#\n",
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(bad); i++) CHECK(!ek_grid_font_cook(arena, sp_cstr_as_str(bad[i]), 2).len);
  // Damaged ones: no crash (the sanitizers watch), a font or nothing.
  for (u32 i = 0; i < 2000; i++) {
    ek_temp_t temp = ek_temp_begin(arena);
    c8 *text = EK_PUSH_ARRAY(arena, c8, good.len);
    EK_MEM_COPY(text, good.data, good.len);
    for (u32 k = 0; k < 3; k++) text[ek_hash_rand(i, k * 2u) % good.len] = (c8)ek_hash_rand(i, k * 2u + 1u);
    ek_grid_font_cook(arena, (sp_str_t){ .data = text, .len = good.len }, 1u + i % 9u);
    ek_temp_end(temp);
  }
  ek_arena_destroy(arena);
}
// ---------------------------------------------------------------------------
// Reflection

typedef enum { REFLECT_SWORD = 3, REFLECT_BOW = 7, REFLECT_STAFF = -2 } reflect_weapon_t;
EK_REFLECT_ENUM(reflect_weapon_t, EK_VALUE(REFLECT_SWORD), EK_VALUE(REFLECT_BOW), EK_VALUE(REFLECT_STAFF));

typedef struct {
  u16 id;
  f32 charge;
  bool worn;
} reflect_item_t;
EK_REFLECT(reflect_item_t, EK_FIELD(u16, id), EK_FIELD(f32, charge, .max = 1, .step = 0.01), EK_FIELD(bool, worn));

typedef struct {
  ek_vec2_t pos;
  f32 speed;
  reflect_weapon_t weapon;
  c8 name[12];
  reflect_item_t items[5];
  u32 item_count;
  s64 score;
  u64 seed;
  f64 time;
  bool alive;
  s8 tilt;
  void *texture;
  u32 secret;
} reflect_player_t;
EK_REFLECT(reflect_player_t, EK_FIELD(ek_vec2_t, pos, .min = -100, .max = 100, .step = 0.5), EK_FIELD(f32, speed, .max = 400),
           EK_FIELD(reflect_weapon_t, weapon), EK_FIELD(c8, name), EK_FIELD(reflect_item_t, items, .len = "item_count"),
           EK_FIELD(u32, item_count), EK_FIELD(s64, score), EK_FIELD(u64, seed), EK_FIELD(f64, time), EK_FIELD(bool, alive),
           EK_FIELD(s8, tilt, .min = -45, .max = 45), EK_FIELD_RAW(texture),
           EK_FIELD(u32, secret, .flags = EK_FIELD_NO_SAVE | EK_FIELD_NO_SEND));

// A later version of the same: moved, renamed, resized, retyped, gone and new.
typedef enum { REFLECT2_AXE, REFLECT2_BOW } reflect_weapon2_t;
EK_REFLECT_ENUM(reflect_weapon2_t, { "REFLECT_AXE", REFLECT2_AXE }, { "REFLECT_BOW", REFLECT2_BOW });
typedef struct {
  c8 name[6];
  s32 score;
  reflect_item_t bag[3];
  u8 bag_count;
  f64 speed;
  reflect_weapon2_t weapon;
  ek_vec3_t pos;
  u32 lives;
  void *texture;
  u8 alive;
} reflect_player2_t;
EK_REFLECT(reflect_player2_t, EK_FIELD(c8, name), EK_FIELD(s32, score), EK_FIELD(reflect_item_t, bag, .was = "items", .len = "bag_count"),
           EK_FIELD(u8, bag_count, .was = "item_count"), EK_FIELD(f64, speed, .max = 100), EK_FIELD(reflect_weapon2_t, weapon),
           EK_FIELD(ek_vec3_t, pos), EK_FIELD(u32, lives), EK_FIELD_RAW(texture), EK_FIELD(u8, alive));

typedef struct { u32 a, b, c; } reflect_hole_t;
EK_REFLECT(reflect_hole_t, EK_FIELD(u32, a), EK_FIELD(u32, c));
typedef struct { u32 a; u32 used[4]; f32 count; } reflect_len_t;
EK_REFLECT(reflect_len_t, EK_FIELD(u32, a), EK_FIELD(u32, used, .len = "count"), EK_FIELD(f32, count));

static reflect_player_t reflect_player(void) {
  reflect_player_t p = { .pos = { 1.5f, -20.0f }, .speed = 123.456f, .weapon = REFLECT_BOW, .name = "Zo\xC3\xAB \"Z\"\n", .item_count = 2,
                         .score = INT64_MIN, .seed = UINT64_MAX, .time = 1.0 / 3.0, .alive = true, .tilt = -7, .texture = &p, .secret = 99 };
  p.items[0] = (reflect_item_t){ 65535, 0.25f, true };
  p.items[1] = (reflect_item_t){ 12, 1.0f, false };
  return p;
}
static bool reflect_same(const reflect_player_t *a, const reflect_player_t *b) {
  return a->pos.x == b->pos.x && a->pos.y == b->pos.y && a->speed == b->speed && a->weapon == b->weapon && sp_cstr_equal(a->name, b->name) &&
         a->item_count == b->item_count && a->items[0].id == b->items[0].id && a->items[0].charge == b->items[0].charge &&
         a->items[0].worn == b->items[0].worn && a->items[1].id == b->items[1].id && a->score == b->score && a->seed == b->seed &&
         a->time == b->time && a->alive == b->alive && a->tilt == b->tilt;
}

static void test_numbers(u32 *failures) {
  c8 buf[32];
  static const struct { f32 v; const c8 *text; } known[] = {
    { 0.0f, "0" }, { -0.0f, "-0" }, { 0.05f, "0.05" }, { 100.0f, "100" }, { 1e20f, "1e20" }, { 16777216.0f, "16777216" }, { 3e-9f, "0.000000003" },
    { 2.5e-20f, "25e-21" }, { 3.4028235e38f, "34028235e31" } };
  for (u32 i = 0; i < EK_ARRAY_COUNT(known); i++) {
    sp_str_t s = ek_f32_to_text(known[i].v, buf);
    if (!sp_str_equal_cstr(s, known[i].text)) EK_LOG(EK_LOG_ERROR, "test", "wrote {} for {}", sp_fmt_str(s), sp_fmt_cstr(known[i].text));
    CHECK(sp_str_equal_cstr(s, known[i].text));
  }
  bool all32 = true, all64 = true;
  u32 long32 = 0;
  for (u32 i = 0; i < 20000; i++) {
    u32 bits = ek_hash_rand(5, i);
    f32 v, back;
    EK_MEM_COPY(&v, &bits, 4);
    sp_str_t s = ek_f32_to_text(v, buf);
    all32 = all32 && s.len < 32 && ek_f32_from_text(s, &back) && EK_MEM_EQ(&back, &v, 4);
    long32 += s.data[0] == 'b';
    u64 wide = (u64)ek_hash_rand(6, i) << 32 | ek_hash_rand(7, i);
    f64 w, wback;
    EK_MEM_COPY(&w, &wide, 8);
    s = ek_f64_to_text(w, buf);
    all64 = all64 && s.len < 32 && ek_f64_from_text(s, &wback) && EK_MEM_EQ(&wback, &w, 8);
  }
  CHECK(all32);
  CHECK(all64);
  CHECK(long32 < 1000); // nearly all have a decimal: the rest are mostly NaN and tiny
  f64 v = 0.0;
  CHECK(ek_f64_from_text(sp_str_lit("1.5E+3"), &v) && v == 1500.0);
  CHECK(ek_f64_from_text(sp_str_lit("123456789012345678901234567890"), &v) && v > 1.2345e29 && v < 1.2346e29);
  CHECK(ek_f64_from_text(sp_str_lit("1e99999"), &v) && v > 1e300);
  CHECK(!ek_f64_from_text(sp_str_lit("1e"), &v) && !ek_f64_from_text(sp_str_lit("."), &v) && !ek_f64_from_text(sp_str_lit("1x"), &v));
}

typedef struct { void *a, *b; } reflect_handles_t; // nothing to save
EK_REFLECT(reflect_handles_t, EK_FIELD_RAW(a), EK_FIELD_RAW(b));
typedef struct { u32 before; reflect_handles_t handles; u32 after; } reflect_holder_t;
EK_REFLECT(reflect_holder_t, EK_FIELD(u32, before), EK_FIELD(reflect_handles_t, handles), EK_FIELD(u32, after));

static void test_reflect(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(64));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  const ek_type_t *type = EK_TYPE(reflect_player_t), *type2 = EK_TYPE(reflect_player2_t);

  // Descriptions.
  CHECK(!ek_type_check(arena, type).len && !ek_type_check(arena, type2).len);
  CHECK(sp_str_contains(ek_type_check(arena, EK_TYPE(reflect_hole_t)), sp_str_lit("reflect_hole_t.a: the field after it isn't listed")));
  CHECK(sp_str_contains(ek_type_check(arena, EK_TYPE(reflect_len_t)), sp_str_lit("reflect_len_t.used: .len")));
  CHECK(ek_type_field(type, sp_str_lit("items"))->count == 5 && !ek_type_field(type, sp_str_lit("item")));
  CHECK(ek_type_hash(type) != ek_type_hash(type2) && ek_type_hash(type) == ek_type_hash(ek_type_clone(arena, type)));
  reflect_player_t p = reflect_player();
  CHECK(sp_str_equal_cstr(ek_type_value_name(EK_TYPE(reflect_weapon_t), &p.weapon), "REFLECT_BOW"));

  // Hot reload's conversion.
  reflect_player2_t p2 = { .lives = 3, .pos = { 0, 0, 9 } };
  p.item_count = 5;
  ek_reflect_convert(type2, &p2, ek_type_clone(arena, type), &p);
  CHECK(sp_cstr_equal(p2.name, "Zo\xC3\xAB ") && p2.score == INT32_MIN && p2.bag_count == 3 && p2.bag[0].id == 65535 && p2.bag[1].charge == 1.0f);
  CHECK(p2.speed == (f64)123.456f && p2.weapon == REFLECT2_BOW && p2.pos.x == 1.5f && p2.pos.z == 9.0f && p2.lives == 3 && p2.texture == p.texture && p2.alive == 1);
  p.item_count = 2;

  // Saves: the same build, then a newer one; limits hold there.
  sp_mem_slice_t save = ek_reflect_save(arena, type, &p, 7);
  reflect_player_t back = { .secret = 5 };
  u32 version = 0;
  CHECK(ek_reflect_load(type, &back, save, &version) == EK_OK && version == 7 && reflect_same(&p, &back) && back.secret == 5 && !back.texture);
  reflect_holder_t holder = { 1, { arena, arena }, 2 }, held = {0};
  CHECK(ek_reflect_load(EK_TYPE(reflect_holder_t), &held, ek_reflect_save(arena, EK_TYPE(reflect_holder_t), &holder, 0), NULL) == EK_OK);
  CHECK(held.before == 1 && held.after == 2 && !held.handles.a);
  p2 = (reflect_player2_t){ .lives = 3 };
  CHECK(ek_reflect_load(type2, &p2, save, NULL) == EK_OK && p2.speed == 100.0 && p2.lives == 3 && p2.bag_count == 2 && !p2.texture);
  p.weapon = REFLECT_STAFF; // the newer build has no such weapon: what was there stays
  p.speed = 1e30f;
  p.items[0].charge = -5.0f;
  EK_MEM_SET(&p.time, 0xFF, 8); // NaN
  p.item_count = 4000;
  save = ek_reflect_save(arena, type, &p, 0);
  back = (reflect_player_t){ .time = 4.0 };
  CHECK(ek_reflect_load(type, &back, save, NULL) == EK_OK && back.weapon == REFLECT_STAFF && back.speed == 400.0f && back.items[0].charge == 0.0f && back.time == 4.0 && back.item_count == 5);
  p2.weapon = REFLECT2_AXE;
  CHECK(ek_reflect_load(type2, &p2, save, NULL) == EK_OK && p2.weapon == REFLECT2_AXE);
  ((u8 *)save.data)[save.len - 3u] ^= 1u;
  back = (reflect_player_t){ .tilt = 1 };
  CHECK(ek_reflect_load(type, &back, save, NULL) == EK_ERR_INVALID_DATA && back.tilt == 1);
  save.len = 10;
  CHECK(ek_reflect_load(type, &back, save, NULL) == EK_ERR_INVALID_DATA);

  // JSON.
  p = reflect_player();
  sp_str_t json = ek_reflect_to_json(arena, type, &p);
  CHECK(sp_str_contains(json, sp_str_lit("\"pos\": { \"x\": 1.5, \"y\": -20 }")) && sp_str_contains(json, sp_str_lit("\"weapon\": \"REFLECT_BOW\"")));
  CHECK(!sp_str_contains(json, sp_str_lit("item_count")) && !sp_str_contains(json, sp_str_lit("secret")) && !sp_str_contains(json, sp_str_lit("texture")));
  back = (reflect_player_t){0};
  ek_json_error_t error;
  bool read = ek_reflect_from_json(type, &back, json, &error);
  if (!read) EK_LOG(EK_LOG_ERROR, "test", "line {}: {}\n{}", sp_fmt_uint(error.line), sp_fmt_cstr(error.what), sp_fmt_str(json));
  CHECK(read && !error.line && reflect_same(&p, &back));
  back = (reflect_player_t){ .speed = 5, .item_count = 3 };
  CHECK(ek_reflect_from_json(type, &back, sp_str_lit("// mine\n{ \"other\": [1, {\"a\": [\"]\"]}, true], \"items\": [{\"id\": 4},], \"tilt\": 1000, \"name\": \"\\u00e9\\ud83d\\ude00 long name\", }"), NULL));
  CHECK(back.speed == 5.0f && back.item_count == 1 && back.items[0].id == 4 && back.tilt == 45 && sp_cstr_equal(back.name, "\xC3\xA9\xF0\x9F\x98\x80 long"));
  static const struct { const c8 *text; u32 line; const c8 *what; } wrong[] = {
    { "{\n\"speed\": 3,\n\"weapon\": \"SPOON\" }", 3, "weapon: not one of its values" }, { "{ \"speed\": \"fast\" }", 1, "speed: a number was expected" },
    { "{ \"alive\": 1 }", 1, "alive: true or false was expected" }, { "{ \"speed\": 1 \"tilt\": 2 }", 1, "speed: a , or } was expected" },
    { "{ \"name\": \"abc", 1, "the text's closing quote is missing" }, { "[]", 1, "a { was expected" }, { "{} x", 1, "something after the closing }" },
    { "{ \"items\": [[]] }", 1, "a { was expected" }, { "{ \"zzz\": }", 1, "a value was expected" } };
  for (u32 i = 0; i < EK_ARRAY_COUNT(wrong); i++) {
    back = (reflect_player_t){ .speed = 5 };
    bool ok = ek_reflect_from_json(type, &back, sp_cstr_as_str(wrong[i].text), &error);
    if (ok || !sp_cstr_equal(error.what, wrong[i].what)) EK_LOG(EK_LOG_ERROR, "test", "json {}: {}", sp_fmt_uint(i), sp_fmt_cstr(error.what));
    CHECK(!ok && error.line == wrong[i].line && sp_cstr_equal(error.what, wrong[i].what) && back.speed == 5.0f);
  }

  // Messages.
  u8 msg[512];
  reflect_player_t sent = reflect_player(), got = {0};
  s32 whole = ek_reflect_pack(type, &sent, NULL, msg, sizeof msg);
  CHECK(whole > 0 && ek_reflect_unpack(type, &got, msg, (u32)whole) && reflect_same(&sent, &got) && !got.secret);
  CHECK(ek_reflect_pack(type, &sent, &sent, msg, sizeof msg) == 0 && ek_reflect_pack(type, &sent, NULL, msg, 8) == -1);
  reflect_player_t now = sent;
  now.pos.x = 1.6f; // under half a step: no news
  CHECK(ek_reflect_pack(type, &now, &sent, msg, sizeof msg) == 0);
  now.pos.x = 90.2f;
  s32 moved = ek_reflect_pack(type, &now, &sent, msg, sizeof msg);
  CHECK(moved > 0 && moved <= 4 && ek_reflect_unpack(type, &got, msg, (u32)moved) && got.pos.x == 90.0f && got.pos.y == -20.0f && got.score == sent.score);
  CHECK(ek_reflect_pack(type, &now, &got, msg, sizeof msg) == 0); // the other end's rounded copy is as good a base
  bool chain = true;
  for (u32 i = 0; i < 500; i++) { // both ends stay the same through any run of changes
    reflect_player_t before = now;
    u32 h = ek_hash_rand(9, i);
    if (h & 1u) now.pos.y = (f32)(h % 300u) - 150.0f;
    if (h & 2u) now.items[(h >> 8) % 5u].charge = (f32)(h >> 16) / 65536.0f;
    if (h & 4u) now.weapon = h & 8u ? REFLECT_SWORD : REFLECT_STAFF;
    if (h & 16u) now.name[(h >> 5) % 11u] = (c8)('a' + h % 26u);
    if (h & 32u) now.alive = !now.alive;
    if (h & 64u) now.seed = h;
    if (h & 128u) now.item_count = (h >> 9) % 6u;
    s32 n = ek_reflect_pack(type, &now, &before, msg, sizeof msg);
    chain = chain && n >= 0 && (n == 0 || ek_reflect_unpack(type, &got, msg, (u32)n)) && ek_reflect_pack(type, &now, &got, msg, sizeof msg) == 0;
  }
  CHECK(chain);
  EK_LOG(EK_LOG_INFO, "test", "reflect: {} bytes in memory, {} in a save, {} in a whole message, {} for one move", sp_fmt_uint(sizeof sent),
         sp_fmt_uint(ek_reflect_save(arena, type, &sent, 0).len), sp_fmt_int(whole), sp_fmt_int(moved));
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}


// The inspector under a mouse that clicks, drags and types anywhere: values stay within their limits, texts end, only
// changes are reported, and what is hidden, read-only or raw isn't touched.
static void test_ui_inspect(u32 *failures) {
  ek_arena_t *arena = ek_arena_create(EK_MB(256));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = ui_measure });
  ek_ui_theme_t theme = ek_ui_theme_dark();
  theme.animation = 0.0f;
  ek_ui_set_theme(ui, &theme);
  ui_run_t r = { ui, ui_input(500, 700) };
  reflect_player_t p = reflect_player();
  void *texture = p.texture;
  p.speed = 100.0f; // hold what the panel holds from the start
  u32 changes = 0;
  bool honest = true, in_range = true, down = false;
  for (u32 f = 0; f < 3000; f++) {
    u32 h = ek_hash_rand(36, f);
    ui_step(&r, 0, h % 97u == 0 ? EK_UI_KEY_BACKSPACE : 0u);
    if (!down || h % 3u == 0) r.in.mouse = (ek_vec2_t){ (f32)(h >> 8 & 511u), (f32)(h >> 17 & 1023u) * 0.7f };
    bool now = down ? h % 4u != 0 : h % 3u == 0;
    r.in.mouse_pressed[0] = now && !down;
    r.in.mouse_released[0] = !now && down;
    r.in.mouse_down[0] = down = now;
    if (h % 11u == 0) r.in.text = sp_str_lit("7");
    reflect_player_t before = p;
    bool changed = false;
    ek_ui_frame_begin(ui, &r.in);
    EK_UI_BOX(ui, "panel", .direction = EK_UI_COLUMN, .width = EK_UI_FIXED(480)) changed = ek_ui_inspect(ui, sp_str_lit("p"), EK_TYPE(reflect_player_t), &p);
    ek_ui_frame_end(ui);
    honest = honest && (changed || EK_MEM_EQ(&before, &p, sizeof p));
    in_range = in_range && p.pos.x >= -100.0f && p.pos.x <= 100.0f && p.pos.y >= -100.0f && p.pos.y <= 100.0f && p.speed >= 0.0f && p.speed <= 400.0f &&
               p.tilt >= -45 && p.tilt <= 45 && p.item_count <= 5 && !p.name[11] && ek_type_value_index(EK_TYPE(reflect_weapon_t), (const u8 *)&p.weapon) < 3;
    changes += changed;
  }
  CHECK(honest);
  CHECK(in_range);
  CHECK(p.texture == texture);
  CHECK(changes > 100);
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
}

// Every parser of files, saves and messages on damaged input. Each case is a valid sample with bytes changed, cut,
// repeated or swapped for numbers at the edges, at the end of an arena of its own, so the address sanitizer sees a read
// one byte past it. Nothing is checked but that they return: run it with ./build -verification test.
// EK_FUZZ=SEED:ROUNDS (Linux) runs it alone, for longer. The sanitizer's stack says which parser; same seed, same case.
typedef enum {
  FUZZ_MODEL, FUZZ_WAV, FUZZ_QOA, FUZZ_MP3, FUZZ_VORBIS, FUZZ_IMAGE, FUZZ_HDR, FUZZ_SVG, FUZZ_TTF, FUZZ_SCRIPT, FUZZ_ACTIONS,
  FUZZ_LATEX, FUZZ_NET, FUZZ_BASE64, FUZZ_INFLATE, FUZZ_TILES, FUZZ_WINDOWS, FUZZ_MPEG1, FUZZ_SAVE, FUZZ_JSON, FUZZ_PACK, FUZZ_WORLD, FUZZ_KINDS,
} fuzz_kind_t;

static void fuzz_one(ek_arena_t *arena, ek_arena_t *scratch, fuzz_kind_t kind, sp_mem_slice_t file, ek_ui_t *ui) {
  sp_str_t text = { .data = (const c8 *)file.data, .len = (u32)file.len };
  ek_audio_info_t info = {0};
  s16 *pcm = NULL, heard[2304];
  switch (kind) {
    case FUZZ_MODEL: {
      ek_model_view_t m;
      sp_mem_slice_t aligned = { ek_arena_push(arena, file.len + 16u, 16), file.len };
      EK_MEM_COPY(aligned.data, file.data, file.len);
      if (ek_model_parse(aligned, &m) == EK_OK) ek_model_world_matrices(&m, EK_PUSH_ARRAY(arena, ek_mat4_t, m.header->node_count + 1u));
      break;
    }
    case FUZZ_WAV: ek_wav_decode(arena, scratch, file, &info, &pcm); break;
    case FUZZ_QOA: {
      ek_qoa_desc_t desc;
      ek_qoa_decode(arena, file, &desc, &pcm);
      break;
    }
    case FUZZ_MP3: {
      if (ek_mp3_info(scratch, file, &info) != EK_OK) break;
      void *mp3 = ek_mp3_open(file, NULL, ek_arena_push(arena, EK_MP3_MEMORY, 16));
      for (u32 i = 0; mp3 && i < 40u && ek_mp3_read(mp3, heard, 1152u); i++) {}
      if (mp3) ek_mp3_seek(mp3, 5000);
      break;
    }
    case FUZZ_VORBIS: {
      u32 memory = 0;
      if (ek_vorbis_info(file, scratch, &info, &memory) != EK_OK) break;
      void *ogg = ek_vorbis_open(file, ek_arena_push(arena, memory, 16), memory);
      for (u32 i = 0; ogg && i < 40u && ek_vorbis_read(ogg, heard, 1024u, 2); i++) {}
      if (ogg) ek_vorbis_seek(ogg, 3000);
      break;
    }
    case FUZZ_IMAGE: {
      ek_image_anim_t anim;
      ek_image_decode_anim(arena, scratch, file, &anim);
      break;
    }
    case FUZZ_HDR: {
      ek_image_hdr_t hdr;
      ek_image_decode_hdr(arena, file, &hdr);
      break;
    }
    case FUZZ_SVG: {
      ek_svg_doc_t doc;
      sp_str_t why = {0};
      ek_svg_parse(text, arena, &doc, &why);
      break;
    }
    case FUZZ_TTF: {
      ek_ttf_t font;
      if (!ek_ttf_count(file) || ek_ttf_open(&font, file, 0) != EK_OK) break;
      c8 name[64];
      ek_ttf_axis_t axes[8];
      ek_ttf_name_default(&font, name, sizeof(name));
      u32 axis_count = EK_MIN(ek_ttf_axes(&font, axes, 8), 8u);
      f32 user[8] = {0};
      for (u32 i = 0; i < axis_count; i++) user[i] = axes[i].max;
      if (axis_count) ek_ttf_set_variation(&font, user, axis_count);
      for (u32 c = 'A'; c < 'A' + 60u; c++) {
        ek_ttf_outline_t outline;
        ek_ttf_box_t box;
        f32 advance, bearing;
        u32 glyph = ek_ttf_glyph(&font, c);
        ek_ttf_outline(&font, glyph, arena, &outline);
        ek_ttf_glyph_box(&font, glyph, &box);
        ek_ttf_hmetrics(&font, glyph, &advance, &bearing);
        ek_ttf_kern(&font, glyph, c - 'A');
      }
      break;
    }
    case FUZZ_SCRIPT: {
      ek_script_t script;
      ek_script_error_t error;
      ek_script_parse(arena, scratch, text, &script, &error);
      break;
    }
    case FUZZ_ACTIONS: {
      static const char *const names[] = { "jump", "move" };
      ek_actions_read(EK_PUSH(arena, ek_actions_t), text, names, 2);
      break;
    }
    case FUZZ_LATEX: {
      sp_str_t why = {0};
      ek_latex_parse(arena, text, &why);
      break;
    }
    case FUZZ_NET: {
      ek_net_addr_t addr;
      ek_net_code_t code;
      ek_net_addr_parse(text, &addr);
      ek_net_code_read(text, &code);
      ek_net_stream_t *stream = EK_PUSH(arena, ek_net_stream_t);
      u8 *space, *msg = ek_arena_push(arena, 64, 1);
      u32 room = ek_net_stream_room(stream, &space), n = (u32)EK_MIN((u64)room, file.len);
      EK_MEM_COPY(space, file.data, n);
      ek_net_stream_got(stream, n);
      while (ek_net_stream_take(stream, msg, 64) > 0) {}
      break;
    }
    case FUZZ_BASE64: {
      sp_mem_slice_t out;
      ek_base64_decode(arena, text, &out);
      break;
    }
    case FUZZ_INFLATE: {
      sp_mem_slice_t out;
      ek_inflate(arena, file, EK_DEFLATE_GZIP, EK_MB(4), &out);
      ek_inflate(arena, file, EK_DEFLATE_ZLIB, EK_MB(4), &out);
      break;
    }
    case FUZZ_TILES: {
      ek_tilemap_t map = ek_tilemap_make(arena, 4, 3, 16);
      ek_tilemap_read_csv(&map, text);
      break;
    }
    case FUZZ_WINDOWS: ek_ui_windows_load(ui, text); break;
    case FUZZ_SAVE: case FUZZ_JSON: case FUZZ_PACK: {
      reflect_player_t p = reflect_player();
      if (kind == FUZZ_JSON) ek_reflect_from_json(EK_TYPE(reflect_player_t), &p, text, NULL);
      if (kind == FUZZ_PACK) ek_reflect_unpack(EK_TYPE(reflect_player_t), &p, file.data, (u32)file.len);
      if (kind == FUZZ_SAVE && file.len >= sizeof(ek_reflect_header_t)) { // with a right CRC: past the first door
        ek_reflect_header_t h;
        EK_MEM_COPY(&h, file.data, sizeof h);
        h.crc = ek_crc32(0, (u8 *)file.data + sizeof h, file.len - sizeof h);
        EK_MEM_COPY(file.data, &h, sizeof h);
        ek_reflect_load(EK_TYPE(reflect_player_t), &p, file, NULL);
        reflect_player2_t p2 = {0};
        ek_reflect_load(EK_TYPE(reflect_player2_t), &p2, file, NULL);
        if (p2.bag_count > 3 || p2.speed > 100.0) __builtin_trap();
      }
      u8 alive;
      EK_MEM_COPY(&alive, &p.alive, 1);
      if (alive > 1 || p.item_count > 5 || p.time - p.time != 0.0 || p.speed - p.speed != 0.0f || (p.tilt < -45 || p.tilt > 45) || p.name[11]) __builtin_trap();
      break;
    }
#if !defined(EK_NO_WORLD)
    case FUZZ_WORLD:
      if (file.len < sizeof(ek_reflect_header_t)) break;
      ek_reflect_header_t h;
      EK_MEM_COPY(&h, file.data, sizeof h);
      h.crc = ek_crc32(0, (u8 *)file.data + sizeof h, file.len - sizeof h);
      EK_MEM_COPY(file.data, &h, sizeof h);
      wt_damaged(arena, file);
      break;
#endif
    case FUZZ_MPEG1: {
      ek_mpeg1_t *m = ek_mpeg1_open(file);
      ek_mpeg1_frame_t frame;
      ek_mpeg1_audio_t audio;
      for (u32 i = 0; m && i < 4u; i++) ek_mpeg1_decode_video(m, &frame), ek_mpeg1_decode_audio(m, &audio);
      if (m) ek_mpeg1_destroy(m);
      break;
    }
    default: break;
  }
}

static void test_damaged_input(u32 *failures, u64 seed, u32 rounds, bool alone) {
  ek_arena_t *keep = ek_arena_create(EK_MB(256)), *arena = ek_arena_create(EK_GB(1)), *scratch = ek_arena_create(EK_GB(1)), *input = ek_arena_create(EK_MB(1));
  ek_lane_group_t *one = ek_lane_group_create(keep, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  ek_ui_t *ui = ek_ui_create(keep, &(ek_ui_host_t){ .measure = ui_measure });
  struct { fuzz_kind_t kind; sp_mem_slice_t file; } samples[64];
  u32 count = 0;
#define FUZZ_ADD(k, slice) (samples[count].kind = (k), samples[count++].file = (slice))
#define FUZZ_TEXT(k, s) FUZZ_ADD(k, ((sp_mem_slice_t){ (void *)(uintptr_t)(s), sizeof(s) - 1u }))
  // most: bytes of the file used, 0 all (a head is enough for the slow ones).
  static const struct { fuzz_kind_t kind; const c8 *path; u32 most; } files[] = {
    { FUZZ_WAV, "samples/13_audio/data/jump.wav", 4000 },
    { FUZZ_QOA, "samples/13_audio/data/coin.qoa", 9000 },
    { FUZZ_MP3, "tests/data/tone.mp3", 9000 },
    { FUZZ_VORBIS, "tests/data/tone.ogg", 9000 },
    { FUZZ_MPEG1, "samples/24_video/data/demo.mpg", 60000 },
    { FUZZ_TTF, "tests/data/fonts/base.ttf", 0 },
    { FUZZ_TTF, "tests/data/fonts/TestGVARFour.ttf", 0 },
    { FUZZ_TTF, "tests/data/fonts/cff1_flex.otf", 0 },
    { FUZZ_TTF, "tests/data/fonts/AdobeVFPrototype-Subset.otf", 0 },
    { FUZZ_TTF, "tests/data/fonts/SourceSansVariable-Roman.anchor.ttf", 0 },
    { FUZZ_TTF, "tests/data/fonts/TTC.ttc", 0 },
    { FUZZ_SCRIPT, "tests/automation/03_keyboard.ekin", 6000 },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(files); i++) {
    sp_mem_slice_t file;
    if (ek_platform_file_read(NULL, keep, sp_cstr_as_str(files[i].path), &file) != EK_OK) continue; // the web
    if (files[i].most) file.len = EK_MIN(file.len, (u64)files[i].most);
    FUZZ_ADD(files[i].kind, file);
  }
  ek_image_t pic = ek_image_make(keep, 24, 17, EK_BLUE);
  ek_image_fill_rect(pic, (ek_image_rect_t){ 3, 4, 9, 8 }, EK_YELLOW, EK_IMAGE_REPLACE);
  for (u32 f = 0; f < EK_IMAGE_FORMATS; f++) {
    FUZZ_ADD(FUZZ_IMAGE, ek_image_encode(keep, scratch, pic, &(ek_image_encode_t){ .format = (ek_image_format_t)f }));
  }
  FUZZ_TEXT(FUZZ_HDR, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 9\n\x02\x02\x00\x09\x89\x10\x89\x20\x04\x01\x02\x03\x04\x85\x30\x89\x80"
                      "\x02\x02\x00\x09\x89\x10\x89\x20\x89\x30\x89\x80");
  static const c8 svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 40'><defs><linearGradient id='g' x1='0' x2='1'><stop offset='0' "
    "stop-color='#f00'/><stop offset='100%' stop-color='rgb(1,2,3)'/></linearGradient></defs><g transform='rotate(20 5 5) "
    "scale(2)'><path d='M1 2L3 4H9V7C1 2 3 4 5 6S7 8 9 1Q1 2 3 4T5 6A4 5 30 0 1 9 9Z' fill='url(#g)'/></g><rect x='1' y='2' "
    "width='9' height='8' rx='2' style='fill:red;stroke:#123'/><polygon points='1,2 3,4 5,1'/></svg>";
  FUZZ_TEXT(FUZZ_SVG, svg);
  FUZZ_TEXT(FUZZ_LATEX, "\\frac{a^{2}+\\sqrt[3]{x_1}}{\\left(\\sum_{i=0}^{n} i\\right)} \\begin{pmatrix}1&2\\\\3&4\\end{pmatrix} \\text{if }x");
  FUZZ_TEXT(FUZZ_ACTIONS, "jump = key SPACE, pad SOUTH, axis LEFT_Y -\nmove = key A, mouse LEFT\n");
  FUZZ_TEXT(FUZZ_NET, "192.168.1.20:4000");
  FUZZ_TEXT(FUZZ_NET, "[2001:db8::1:192.0.2.1]:65535");
  FUZZ_TEXT(FUZZ_NET, "\x04\x00ping\x02\x00ok\x05\x00hello");
  static c8 code_text[EK_NET_CODE_TEXT];
  ek_net_code_t code = { .count = 2, .secret = 0x12345678u };
  ek_net_addr_parse(sp_str_lit("10.0.0.7:4000"), &code.addrs[0]);
  ek_net_addr_parse(sp_str_lit("[2001:db8::7]:4001"), &code.addrs[1]);
  FUZZ_ADD(FUZZ_NET, ((sp_mem_slice_t){ (u8 *)code_text, ek_net_code_write(&code, code_text) }));
  FUZZ_TEXT(FUZZ_BASE64, "aGVsbG8gd29ybGQsIGhlbGxvIHdvcmxkIQ==");
  FUZZ_ADD(FUZZ_INFLATE, ek_deflate(keep, scratch, (sp_mem_slice_t){ (void *)(uintptr_t)svg, sizeof(svg) }, EK_DEFLATE_GZIP, 6));
  FUZZ_ADD(FUZZ_INFLATE, ek_deflate(keep, scratch, (sp_mem_slice_t){ (void *)(uintptr_t)svg, sizeof(svg) }, EK_DEFLATE_ZLIB, 6));
  FUZZ_TEXT(FUZZ_TILES, "1,2,3,4\n5,6,7,8\n9,10,11,12\n");
  sp_str_t windows = ek_ui_windows_save(ui, keep);
  reflect_player_t player = reflect_player();
  FUZZ_ADD(FUZZ_SAVE, ek_reflect_save(keep, EK_TYPE(reflect_player_t), &player, 1));
  sp_str_t json = ek_reflect_to_json(keep, EK_TYPE(reflect_player_t), &player);
  FUZZ_ADD(FUZZ_JSON, ((sp_mem_slice_t){ (void *)(uintptr_t)json.data, json.len }));
  u8 *message = ek_arena_push(keep, 512, 1);
  FUZZ_ADD(FUZZ_PACK, ((sp_mem_slice_t){ message, (u64)ek_reflect_pack(EK_TYPE(reflect_player_t), &player, NULL, message, 512) }));
#if !defined(EK_NO_WORLD)
  FUZZ_ADD(FUZZ_WORLD, wt_damaged_sample(keep));
#endif
  FUZZ_ADD(FUZZ_WINDOWS, ((sp_mem_slice_t){ (void *)(uintptr_t)windows.data, windows.len }));
  { // a small model: a triangle, one of everything that points at something else
    enum { VERTICES = 3, INDICES = 3 };
    u64 at = (sizeof(ek_model_header_t) + 15u) & ~15ull;
    u8 *b = ek_arena_push(keep, 4096, 16);
    ek_model_header_t *h = (ek_model_header_t *)b;
    *h = (ek_model_header_t){ .magic = EK_MODEL_MAGIC, .version = EK_MODEL_VERSION, .vertex_count = VERTICES, .index_count = INDICES,
                              .primitive_count = 1, .mesh_count = 1, .node_count = 2, .material_count = 1, .image_count = 1 };
#define FUZZ_SECTION(field, n, type) (h->field = at, at = (at + (n) * sizeof(type) + 15u) & ~15ull)
    FUZZ_SECTION(vertices_at, VERTICES, ek_mesh_vertex_t);
    FUZZ_SECTION(indices_at, INDICES, u32);
    FUZZ_SECTION(primitives_at, 1, ek_model_primitive_t);
    FUZZ_SECTION(meshes_at, 1, ek_model_mesh_t);
    FUZZ_SECTION(nodes_at, 2, ek_model_node_t);
    FUZZ_SECTION(materials_at, 1, ek_model_material_t);
    FUZZ_SECTION(images_at, 1, ek_model_image_t);
#undef FUZZ_SECTION
    h->size = at;
    for (u32 i = 0; i < INDICES; i++) ((u32 *)(b + h->indices_at))[i] = i;
    *(ek_model_primitive_t *)(b + h->primitives_at) = (ek_model_primitive_t){ .vertex_count = VERTICES, .index_count = INDICES };
    *(ek_model_mesh_t *)(b + h->meshes_at) = (ek_model_mesh_t){ .primitive_count = 1 };
    ek_model_node_t *nodes = (ek_model_node_t *)(b + h->nodes_at);
    nodes[0].parent = -1;
    for (u32 t = 0; t < EK_MODEL_TEX_COUNT; t++) ((ek_model_material_t *)(b + h->materials_at))->textures[t].image = -1;
    ek_model_view_t view;
    CHECK(ek_model_parse((sp_mem_slice_t){ b, at }, &view) == EK_OK);
    FUZZ_ADD(FUZZ_MODEL, ((sp_mem_slice_t){ b, at }));
  }
#undef FUZZ_TEXT
#undef FUZZ_ADD
  static const u32 edges[] = { 0, 1, 0x7f, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000u, 0xffffffffu };
  u64 ran[FUZZ_KINDS] = {0};
  for (u32 s = 0; s < count; s++) {
    if (!samples[s].file.len) continue;
    fuzz_kind_t kind = samples[s].kind;
    u32 times = kind == FUZZ_MPEG1 ? EK_MAX(rounds / 40u, 1u) : kind == FUZZ_VORBIS || kind == FUZZ_MP3 ? EK_MAX(rounds / 8u, 1u) : rounds;
    for (u32 i = 0; i < times; i++) {
      ek_rng_t rng = ek_rng_seed(seed * 1000003u + i, s);
      u64 len = samples[s].file.len;
      if (ek_rng_u32(&rng) % 4u == 0) len = ek_rng_u32(&rng) % (len + 1u);
      ek_arena_clear(input);
      u8 *bad = ek_arena_push(input, EK_MAX(len, 1u), 16);
      EK_MEM_COPY(bad, samples[s].file.data, len);
      for (u32 k = ek_rng_u32(&rng) % 6u; len && k > 0; k--) {
        u64 head = EK_MIN(len, 256u), at = ek_rng_u32(&rng) % (ek_rng_u32(&rng) % 2u ? head : len);
        u32 edge = edges[ek_rng_u32(&rng) % EK_ARRAY_COUNT(edges)], bytes = 1u << ek_rng_u32(&rng) % 3u;
        switch (ek_rng_u32(&rng) % 4u) {
          case 0: bad[at] = (u8)ek_rng_u32(&rng); break;
          case 1: bad[at] ^= (u8)(1u << (ek_rng_u32(&rng) % 8u)); break;
          case 2:
            for (u32 b = 0; b < bytes && at + b < len; b++) bad[at + b] = (u8)(edge >> (8u * (s & 1u ? b : bytes - 1u - b)));
            break;
          default: { // a piece of it again somewhere else
            u64 from = ek_rng_u32(&rng) % len, n = 1u + ek_rng_u32(&rng) % 32u, room = len - EK_MAX(at, from);
            __builtin_memmove(bad + at, bad + from, (size_t)EK_MIN(n, room));
          }
        }
      }
      fuzz_one(arena, scratch, kind, (sp_mem_slice_t){ bad, len }, ui);
      ek_arena_clear(arena);
      ek_arena_clear(scratch);
      ran[kind]++;
    }
  }
  for (u32 k = 0; alone && k < FUZZ_KINDS; k++) EK_LOG(EK_LOG_INFO, "fuzz", "kind {}: {} cases", sp_fmt_uint(k), sp_fmt_uint(ran[k]));
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(input);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);
  ek_arena_destroy(keep);
}

int main(void) {
  u32 failures = 0;
#if defined(EK_PLATFORM_LINUX)
  const c8 *fuzz = getenv("EK_FUZZ");
  if (fuzz) {
    u32 of[2] = {0}, at = 0; // seed, rounds
    for (; *fuzz; fuzz++) {
      if (*fuzz == ':') at = 1;
      else if (*fuzz >= '0' && *fuzz <= '9') of[at] = of[at] * 10u + (u32)(*fuzz - '0');
    }
    test_damaged_input(&failures, of[0], of[1], true);
    return failures != 0;
  }
#endif
  test_arena(&failures);
  test_arena_chained(&failures);
  test_pool(&failures);
  test_event_queue(&failures);
  test_window_caps(&failures);
  test_input(&failures);
  test_hash_image(&failures);
  test_script(&failures);
  test_pads(&failures);
  test_digests(&failures);
  test_random(&failures);
  test_deflate(&failures);
  test_mul(&failures);
  test_camera(&failures);
  test_math_scalar(&failures);
  test_math_matrices(&failures);
  test_math_quat(&failures);
  test_math_geometry(&failures);
  test_dynres(&failures);
  test_mesh_gen(&failures);
  test_surfel(&failures);
  test_environment(&failures);
  test_sort_big(&failures);
  test_sort_count_or(&failures);
  test_net(&failures);
  test_trig(&failures);
  test_lanes(&failures);
  test_ttf(&failures);
  test_text(&failures);
  test_platform_pure(&failures);
  test_paths(&failures);
  test_files(&failures);
  test_audio(&failures);
  test_vector(&failures);
  test_shapes_svg(&failures);
  test_color_font(&failures);
  test_ui(&failures);
  test_ui_pool(&failures);
  test_ui_nav(&failures);
  test_ui_nav_lists(&failures);
  test_numbers(&failures);
  test_reflect(&failures);
  test_ui_inspect(&failures);
  test_frame_time(&failures);
  test_grid_font(&failures);
  test_damaged_input(&failures, 1, 60, false);
  test_ui_apps(&failures);
  test_anim(&failures);
  test_redteam_regressions(&failures);
  test_video(&failures);
  test_math_and_morph(&failures);
  test_color_noise(&failures);
  test_qoi(&failures);
  test_images(&failures);
  test_image_filters(&failures);
  test_phys2d(&failures);
  test_world(&failures);
  test_actions(&failures);
  test_sprite_anim(&failures);
  test_particles(&failures);
  test_tilemap(&failures);
  ek_arena_t *spatial = ek_arena_create(EK_MB(64));
  test_spatial(&failures, spatial);
  ek_arena_destroy(spatial);
  if (failures) {
    EK_LOG(EK_LOG_ERROR, "test", "{} checks failed", sp_fmt_uint(failures));
  } else {
    EK_LOG(EK_LOG_INFO, "test", "all checks passed");
  }
  return (int)EK_MIN(failures, 125u);
}
