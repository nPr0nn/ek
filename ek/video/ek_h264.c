// H.264 encoding (ek_video.h) over minih264e (_vendors/minih264, CC0): the
// only file that includes it. Its memory is the caller's (sized by
// H264E_sizeof, from the arena), so it allocates nothing itself. A constant
// quantizer (qp_min = qp_max) gives an even quality: demos don't stream, so
// the bitrate is what the picture needs. Pure. Unity fragment.

#define MINIH264_IMPLEMENTATION
#define H264E_MAX_THREADS 0 // one thread: the capture runs it on its own timeline
#include "minih264/minih264e.h"
// What its implementation defines, gone again: the unity build goes on after it
// (one source file for the whole program). Every #define past its public part.
#undef ABS
#undef ADJUSTABLE
#undef ALIGN
#undef ALIGN_128BIT
#undef ALIGN2
#undef ALLOC
#undef ALPHA_OFS
#undef AVAIL
#undef AVAIL_L
#undef AVAIL_T
#undef AVAIL_TL
#undef AVAIL_TR
#undef BETA_OFS
#undef BS_BITS
#undef BS_CLOSE
#undef BS_OPEN
#undef BS_PUT
#undef CMP_1
#undef CMP_BETA
#undef CODE
#undef CODE8
#undef default_base_mode_flag
#undef dependency_id
#undef DQP_CHROMA
#undef h264e_bs_byte_align
#undef h264e_bs_byte_align_neon
#undef h264e_bs_flush
#undef h264e_bs_flush_neon
#undef h264e_bs_get_pos_bits
#undef h264e_bs_get_pos_bits_neon
#undef h264e_bs_init_bits
#undef h264e_bs_init_bits_neon
#undef h264e_bs_put_bits
#undef h264e_bs_put_bits_neon
#undef h264e_bs_put_golomb
#undef h264e_bs_put_golomb_neon
#undef h264e_bs_put_sgolomb
#undef h264e_bs_put_sgolomb_neon
#undef H264E_CONFIGS_COUNT
#undef h264e_copy_16x16
#undef h264e_copy_8x8
#undef h264e_copy_borders
#undef h264e_copy_borders_neon
#undef h264e_deblock_chroma
#undef h264e_deblock_luma
#undef h264e_denoise_run
#undef H264E_ENABLE_DENOISE
#undef H264E_ENABLE_NEON
#undef H264E_ENABLE_PLAIN_C
#undef H264E_ENABLE_SSE2
#undef h264e_intra_choose_4x4
#undef h264e_intra_predict_16x16
#undef h264e_intra_predict_chroma
#undef h264e_qpel_average_wh_align
#undef h264e_qpel_interpolate_chroma
#undef h264e_qpel_interpolate_luma
#undef h264e_quant_chroma_dc
#undef h264e_quant_luma_dc
#undef H264E_RATE_CONTROL_GOLDEN_FRAMES
#undef h264e_restrict
#undef h264e_sad_mb_unlaign_8x8
#undef h264e_sad_mb_unlaign_wh
#undef h264e_transform_add
#undef h264e_transform_sub_quant_dequant
#undef h264e_vlc_encode
#undef h264e_vlc_encode_neon
#undef HALFSUM
#undef IS_ALIGNED
#undef IS_NULL
#undef L0
#undef L1
#undef L2
#undef L3
#undef log2_max_frame_num_minus4
#undef MAP_NAME
#undef MAX
#undef MAX8X8_MODES
#undef MAX_LONG_TERM_FRAMES
#undef MAX_MV_CAND
#undef MB_FLAG_SLICE_START_DEBLOCK_2
#undef MB_FLAG_SVC_INTRA
#undef me_mv_cand_cost
#undef MIN
#undef minih264_cpuid
#undef MINIH264_ONLY_SIMD
#undef MIN_QP
#undef MM_LOAD_8TO16
#undef MM_LOAD_8TO16_2
#undef MM_LOAD_REG
#undef MUL_LAMBDA
#undef MV_GUARD
#undef MV_NA
#undef MVPRED_L
#undef MVPRED_MEDIAN
#undef MVPRED_U
#undef MVPRED_UR
#undef MV_RANGE
#undef NNZ_NA
#undef OFFS_DEQUANT_VECT
#undef OFFS_QUANT_VECT
#undef OFFS_RND_INTER
#undef OFFS_RND_INTRA
#undef OFFS_THR_1_OFF
#undef OFFS_THR2_INTER
#undef OFFS_THR_2_OFF
#undef OFFS_THR_INTER
#undef ONE_BILIN
#undef Q_BILIN
#undef QDQ_MODE_CHROMA
#undef QDQ_MODE_INTER
#undef QDQ_MODE_INTRA_16
#undef QDQ_MODE_INTRA_4
#undef quality_id
#undef SCALABLE_BASELINE
#undef SE
#undef SLICE_TYPE_I
#undef SLICE_TYPE_P
#undef SMOOTH
#undef SQR
#undef SQRP
#undef STARTCODE_4BYTES
#undef SUM_DIF
#undef SWAP
#undef SWAP32
#undef SWAP_XMM
#undef SWAP_XMM2
#undef T1
#undef TEST
#undef TR16
#undef TR32
#undef TR8
#undef TRANSFORM
#undef TRANSPOSE_BLOCK
#undef U
#undef U0
#undef U1
#undef U2
#undef U3
#undef U4
#undef U5
#undef U6
#undef U7
#undef UE
#undef uintptr_t
#undef UL
#undef UNZIGSAG_IN_QUANT
#undef VTEST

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
