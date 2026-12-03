// H.264 encoding (ek_video.h) over minih264e (_vendors/minih264, CC0): the
// only file that includes it. Its memory is the caller's (sized by
// H264E_sizeof, from the arena), so it allocates nothing itself. A constant
// quantizer (qp_min = qp_max) gives an even quality: demos don't stream, so
// the bitrate is what the picture needs. Pure. Unity fragment.

#define H264E_MAX_THREADS 0 // one thread: the capture runs it on its own timeline
#include "minih264/minih264e.h"

struct ek_h264 {
  H264E_persist_t *enc;
  H264E_scratch_t *scratch;
  H264E_run_param_t run;
  u32 width, height;
  u32 y_stride, c_stride; // minih264e SIMD requires luma & chroma strides multiple of 8 (width multiple of 16)
  u8 *pad_y, *pad_u, *pad_v;
};

ek_h264_t *ek_h264_create(ek_arena_t *arena, const ek_h264_desc_t *desc) {
  if (!desc->width || !desc->height || (desc->width & 1u) || (desc->height & 1u)) return NULL;
  f32 fps = desc->fps > 0.0f ? desc->fps : 60.0f;
  H264E_create_param_t par = {
    .width = (int)desc->width,
    .height = (int)desc->height,
    .gop = (int)(desc->key_every ? desc->key_every : (u32)(fps * 2.0f + 0.5f)),
    .const_input_flag = 1, // pads non-multiple-of-16 sizes (e.g. 1920x1080) and keeps input intact
    .temporal_denoise_flag = 0,
  };
#if H264E_SVC_API
  par.num_layers = 1;
#endif
  int persist_bytes = 0, scratch_bytes = 0;
  if (H264E_sizeof(&par, &persist_bytes, &scratch_bytes) != H264E_STATUS_SUCCESS || persist_bytes <= 0 || scratch_bytes <= 0) {
    return NULL;
  }
  ek_h264_t *h = EK_PUSH(arena, ek_h264_t);
  h->enc = ek_arena_push(arena, (u64)persist_bytes, 64);
  h->scratch = ek_arena_push(arena, (u64)scratch_bytes, 64);
  if (!h->enc || !h->scratch || H264E_init(h->enc, &par) != H264E_STATUS_SUCCESS) return NULL;
  u32 quality = desc->quality ? EK_MIN(desc->quality, 100u) : 70u;
  int qp = 51 - (int)((quality * 41u + 50u) / 100u); // 100: 10, 70: 22, 1: 51
  u32 speed = desc->speed ? EK_MIN(desc->speed, 10u) - 1u : 5u; // 1..10 -> minih264e 0..9; 0 -> 5
  h->run = (H264E_run_param_t){
    .encode_speed = (int)speed,
    .qp_min = qp,
    .qp_max = qp,
  };
  h->width = desc->width;
  h->height = desc->height;
  h->y_stride = (desc->width + 15u) & ~15u;
  h->c_stride = h->y_stride / 2u;
  if (h->y_stride != h->width) {
    // Non-multiple-of-16 widths (e.g. tiled windows like 1236x1390): repack rows to 16-byte-aligned stride.
    u32 ch = (desc->height + 1u) / 2u;
    h->pad_y = ek_arena_push(arena, (u64)h->y_stride * desc->height, 64);
    h->pad_u = ek_arena_push(arena, (u64)h->c_stride * ch, 64);
    h->pad_v = ek_arena_push(arena, (u64)h->c_stride * ch, 64);
    if (!h->pad_y || !h->pad_u || !h->pad_v) return NULL;
  }
  return h;
}

static void ek_h264_repack_plane(u8 *dst, u32 dst_stride, const u8 *src, u32 src_w, u32 rows) {
  u32 pad = dst_stride - src_w;
  for (u32 r = 0; r < rows; r++) {
    const u8 *sr = src + (u64)r * src_w;
    u8 *dr = dst + (u64)r * dst_stride;
    EK_MEM_COPY(dr, sr, src_w);
    if (pad) EK_MEM_SET(dr + src_w, sr[src_w - 1u], pad);
  }
}

bool ek_h264_encode(ek_h264_t *h, u8 *y, u8 *u, u8 *v, sp_mem_slice_t *out, bool *key) {
  u32 cw = (h->width + 1u) / 2u, ch = (h->height + 1u) / 2u;
  u8 *in_y = y, *in_u = u, *in_v = v;
  if (h->pad_y) {
    ek_h264_repack_plane(h->pad_y, h->y_stride, y, h->width, h->height);
    ek_h264_repack_plane(h->pad_u, h->c_stride, u, cw, ch);
    ek_h264_repack_plane(h->pad_v, h->c_stride, v, cw, ch);
    in_y = h->pad_y;
    in_u = h->pad_u;
    in_v = h->pad_v;
  }
  H264E_io_yuv_t frame = { .yuv = { in_y, in_u, in_v }, .stride = { (int)h->y_stride, (int)h->c_stride, (int)h->c_stride } };
  unsigned char *coded = NULL;
  int size = 0;
  if (H264E_encode(h->enc, h->scratch, &h->run, &frame, &coded, &size) != H264E_STATUS_SUCCESS || size <= 0) return false;
  *out = (sp_mem_slice_t){ .data = coded, .len = (u64)size };
  // An IDR slice (NAL type 5) in the frame: it is a key frame.
  bool idr = false;
  for (u64 i = 0; i + 3u < (u64)size; i++) {
    if (coded[i] == 0 && coded[i + 1u] == 0 && coded[i + 2u] == 1 && (coded[i + 3u] & 0x1Fu) == 5u) {
      idr = true;
      break;
    }
  }
  *key = idr;
  return true;
}
