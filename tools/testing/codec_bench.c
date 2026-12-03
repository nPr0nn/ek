// The codecs' benchmark: encode and decode speed of our own codecs on
// synthetic data, best of several runs. Build it with ./build tools (-O2).
//
//   out/tools/codec_bench [qoa|qoi] [runs]
#define EK_BASE_ONLY
#include "ek_engine.c"

typedef struct {
  u64 best;
  u64 out;
} bench_time_t;

static f64 bench_rate(u64 units, u64 ns) {
  return ns ? (f64)units * 1e3 / (f64)ns : 0.0; // units per microsecond = millions per second
}

// 10 s of stereo 48 kHz: two sines, a chirp and noise.
static s16 *bench_audio(ek_arena_t *arena, u64 n) {
  s16 *pcm = ek_arena_push(arena, n * 2 * sizeof(s16), 16);
  ek_rng_t rng = ek_rng_seed(1, 1);
  for (u64 i = 0; i < n; i++) {
    f32 t = (f32)i / 48000.0f;
    for (u32 c = 0; c < 2; c++) {
      f32 v = 9000.0f * ek_sinf(t * (220.0f + 110.0f * (f32)c) * 6.2831853f) +
              6000.0f * ek_sinf(t * t * 400.0f * 6.2831853f) + 1500.0f * (ek_rng_f32(&rng) * 2.0f - 1.0f);
      pcm[i * 2 + c] = (s16)EK_CLAMP(v, -32768.0f, 32767.0f);
    }
  }
  return pcm;
}

static void bench_qoa(ek_arena_t *arena, u32 runs) {
  u64 n = 48000u * 10u;
  s16 *pcm = bench_audio(arena, n);
  s16 *out = ek_arena_push(arena, (n + EK_QOA_FRAME) * 2 * sizeof(s16), 16);
  u64 enc = UINT64_MAX, dec = UINT64_MAX;
  for (u32 r = 0; r < runs; r++) {
    ek_temp_t t = ek_temp_begin(arena);
    u64 t0 = ek_platform_time_ns();
    ek_qoa_encode(arena, pcm, n, 2, 48000);
    u64 t1 = ek_platform_time_ns();
    enc = EK_MIN(enc, t1 - t0);
    ek_temp_end(t);
  }
  sp_mem_slice_t file = ek_qoa_encode(arena, pcm, n, 2, 48000);
  ek_audio_info_t info;
  ek_qoa_info(file, &info);
  for (u32 r = 0; r < runs; r++) {
    u64 t0 = ek_platform_time_ns();
    ek_qoa_decode_frames(file, &info, 0, ek_qoa_frame_count(&info), out);
    u64 t1 = ek_platform_time_ns();
    dec = EK_MIN(dec, t1 - t0);
  }
  sp_log("qoa, 10 s stereo 48 kHz ({} bytes): encode {} Msamples/s ({} ms), decode {} Msamples/s ({} ms)",
         sp_fmt_uint(file.len), sp_fmt_float(bench_rate(n * 2, enc)), sp_fmt_float((f64)enc / 1e6),
         sp_fmt_float(bench_rate(n * 2, dec)), sp_fmt_float((f64)dec / 1e6));
}

// 2048x2048 test images. A photo: gradients, waves and grain, opaque. A UI:
// flat panels, rounded edges, glyph-like specks over a transparent background.
static ek_image_t bench_image(ek_arena_t *arena, bool photo) {
  u32 w = 2048, h = 2048;
  ek_image_t im = ek_image_alloc(arena, w, h, false);
  ek_rng_t rng = ek_rng_seed(photo ? 2 : 3, 1);
  for (u32 y = 0; y < h; y++) {
    for (u32 x = 0; x < w; x++) {
      u8 *p = im.rgba + ((u64)y * w + x) * 4u;
      if (photo) {
        f32 fx = (f32)x / (f32)w, fy = (f32)y / (f32)h;
        f32 wave = 40.0f * ek_sinf(fx * 17.0f + 3.0f * ek_sinf(fy * 5.0f)) * ek_cosf(fy * 11.0f);
        for (u32 c = 0; c < 3; c++) {
          f32 v = 60.0f + 120.0f * (c == 0 ? fx : c == 1 ? fy : 1.0f - fx * fy) + wave + (f32)ek_rng_range(&rng, -6, 6);
          p[c] = (u8)EK_CLAMP(v, 0.0f, 255.0f);
        }
        p[3] = 255;
      } else {
        u32 panel = (x / 256u + y / 192u) % 5u, inset = EK_MIN(EK_MIN(x % 256u, 255u - x % 256u), EK_MIN(y % 192u, 191u - y % 192u));
        static const u8 colors[5][4] = { { 30, 32, 40, 255 }, { 45, 50, 62, 255 }, { 220, 220, 225, 255 }, { 70, 130, 220, 255 }, { 0, 0, 0, 0 } };
        EK_MEM_COPY(p, colors[panel], 4);
        if (inset < 3u && panel != 4u) p[3] = (u8)(85u * inset); // soft edges
        if (panel < 3u && (y % 24u) > 6u && (y % 24u) < 18u && (x % 256u) > 16u && (x % 256u) < 200u && ek_rng_below(&rng, 3) == 0) {
          p[0] = p[1] = p[2] = panel == 2u ? 20 : 235; // text
        }
      }
    }
  }
  return im;
}

static void bench_qoi(ek_arena_t *arena, ek_arena_t *scratch, u32 runs) {
  for (u32 kind = 0; kind < 2; kind++) {
    ek_temp_t t = ek_temp_begin(arena);
    ek_image_t im = bench_image(arena, kind == 0);
    u64 pixels = (u64)im.width * im.height;
    static const ek_image_format_t formats[] = { EK_IMAGE_QOI, EK_IMAGE_PNG };
    for (u32 f = 0; f < EK_ARRAY_COUNT(formats); f++) {
      u64 enc = UINT64_MAX, dec = UINT64_MAX;
      sp_mem_slice_t file = { 0 };
      for (u32 r = 0; r < (formats[f] == EK_IMAGE_PNG ? 2u : runs); r++) {
        ek_temp_t e = ek_temp_begin(arena);
        u64 t0 = ek_platform_time_ns();
        sp_mem_slice_t got = ek_image_encode(arena, scratch, im, &(ek_image_encode_t){ .format = formats[f] });
        u64 t1 = ek_platform_time_ns();
        enc = EK_MIN(enc, t1 - t0);
        ek_temp_end(e);
        if (r == 0) {
          file = ek_image_encode(arena, scratch, im, &(ek_image_encode_t){ .format = formats[f] });
          (void)got;
        }
      }
      bool same = false;
      for (u32 r = 0; r < (formats[f] == EK_IMAGE_PNG ? 2u : runs); r++) {
        ek_temp_t e = ek_temp_begin(arena);
        ek_image_t back;
        u64 t0 = ek_platform_time_ns();
        ek_image_decode(arena, scratch, file, &back);
        u64 t1 = ek_platform_time_ns();
        dec = EK_MIN(dec, t1 - t0);
        same = back.rgba && EK_MEM_EQ(back.rgba, im.rgba, pixels * 4u);
        ek_temp_end(e);
      }
      sp_log("{} {}: {} bytes, lossless {}: encode {} MP/s ({} ms), decode {} MP/s ({} ms)", sp_fmt_cstr(f ? "png" : "qoi"),
             sp_fmt_cstr(kind ? "ui" : "photo"), sp_fmt_uint(file.len), sp_fmt_cstr(same ? "yes" : "NO"),
             sp_fmt_float(bench_rate(pixels, enc)), sp_fmt_float((f64)enc / 1e6), sp_fmt_float(bench_rate(pixels, dec)),
             sp_fmt_float((f64)dec / 1e6));
    }
    ek_temp_end(t);
  }
}

int main(int argc, char **argv) {
  ek_arena_t *arena = ek_arena_create(EK_GB(1));
  ek_arena_t *scratch = ek_arena_create(EK_GB(1));
  const c8 *which = argc > 1 ? argv[1] : "all";
  u32 runs = argc > 2 ? (u32)sp_parse_u64(sp_cstr_as_str(argv[2])) : 7u;
  if (!runs) runs = 7;
  bool all = sp_cstr_equal(which, "all");
  if (all || sp_cstr_equal(which, "qoa")) bench_qoa(arena, runs);
  if (all || sp_cstr_equal(which, "qoi")) bench_qoi(arena, scratch, runs);
  ek_arena_destroy(scratch);
  ek_arena_destroy(arena);
  return 0;
}
